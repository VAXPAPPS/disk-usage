/// @file disk_scanner.cpp
/// @brief High-speed POSIX disk usage analyzer with hardlink dedup, mount isolation, and Trash.

#include "core/disk_scanner.hpp"

#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace fs = std::filesystem;

namespace vdu {

namespace {

bool isPseudoFs(const std::string& fstype) {
    static const char* kSkip[] = {
        "proc", "sysfs", "devtmpfs", "devpts", "tmpfs", "cgroup", "cgroup2",
        "pstore", "securityfs", "debugfs", "tracefs", "configfs", "fusectl",
        "mqueue", "hugetlbfs", "autofs", "squashfs", "overlay", "ramfs",
        "efivarfs", "bpf", "nsfs", "binfmt_misc", "rpc_pipefs", "fuse.portal",
        "fuse.gvfsd-fuse", "fuse.lxcfs",
    };
    for (const char* s : kSkip) {
        if (fstype == s) return true;
    }
    return false;
}

bool isVirtualRootPath(const std::string& p) {
    return p == "/proc" || p == "/sys" || p == "/dev" || p == "/run";
}

uint64_t devInoHash(dev_t dev, ino_t ino) noexcept {
    uint64_t a = static_cast<uint64_t>(dev);
    uint64_t b = static_cast<uint64_t>(ino);
    return (a * 11400714819323198485ULL) ^ (b + 0x9e3779b97f4a7c15ULL + (a << 6) + (a >> 2));
}

std::string unescapeMountPath(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 3 < raw.size() &&
            raw[i + 1] >= '0' && raw[i + 1] <= '7' &&
            raw[i + 2] >= '0' && raw[i + 2] <= '7' &&
            raw[i + 3] >= '0' && raw[i + 3] <= '7') {
            int val = (raw[i + 1] - '0') * 64 + (raw[i + 2] - '0') * 8 + (raw[i + 3] - '0');
            out.push_back(static_cast<char>(val));
            i += 3;
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

std::string urlEncodePath(const std::string& path) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(path.size() + 16);
    for (unsigned char c : path) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

std::shared_ptr<FsNode> scanRecursive(const std::string& path,
                                      const std::string& name,
                                      dev_t root_dev,
                                      bool stay_on_fs,
                                      int depth,
                                      std::unordered_set<uint64_t>& seen_hardlinks,
                                      ScanProgress& progress) {
    if (progress.cancel.load(std::memory_order_relaxed)) return nullptr;

    struct stat st{};
    if (lstat(path.c_str(), &st) != 0) {
        progress.skipped_dirs.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }

    // Never follow symlinks
    if (S_ISLNK(st.st_mode)) return nullptr;

    // Stay on same filesystem when requested (prevents double-counting /proc, /sys, mounts)
    if (stay_on_fs && depth > 0 && st.st_dev != root_dev) return nullptr;
    if (depth > 0 && isVirtualRootPath(path)) return nullptr;

    auto node = std::make_shared<FsNode>();
    node->name        = name;
    node->full_path   = path;
    node->is_dir      = S_ISDIR(st.st_mode);
    node->mtime_epoch = static_cast<uint64_t>(st.st_mtime);

    if (!node->is_dir) {
        // Hardlink deduplication: count multi-linked regular files once
        if (st.st_nlink > 1) {
            if (!seen_hardlinks.insert(devInoHash(st.st_dev, st.st_ino)).second) {
                return nullptr;
            }
        }
        uint64_t alloc = static_cast<uint64_t>(st.st_blocks) * 512ULL;
        uint64_t appar = (st.st_size > 0) ? static_cast<uint64_t>(st.st_size) : 0ULL;
        node->allocated_bytes = (alloc > 0) ? alloc : appar;
        node->apparent_bytes  = appar;
        node->file_count      = 1;
        progress.scanned_bytes.fetch_add(node->allocated_bytes, std::memory_order_relaxed);
        progress.scanned_files.fetch_add(1, std::memory_order_relaxed);
        return node;
    }

    // Directory traversal via POSIX opendir/readdir (faster & immune to invalid UTF-8)
    DIR* dir = opendir(path.c_str());
    if (!dir) {
        node->unreadable = true;
        progress.skipped_dirs.fetch_add(1, std::memory_order_relaxed);
        return node;
    }

    node->dir_count = 1;
    uint64_t dir_self_alloc = static_cast<uint64_t>(st.st_blocks) * 512ULL;
    node->allocated_bytes = dir_self_alloc;
    node->apparent_bytes  = (st.st_size > 0) ? static_cast<uint64_t>(st.st_size) : 0ULL;

    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        if (progress.cancel.load(std::memory_order_relaxed)) break;
        const char* dname = ent->d_name;
        if (dname[0] == '.' && (dname[1] == '\0' || (dname[1] == '.' && dname[2] == '\0'))) {
            continue;
        }
        std::string child_path = (path == "/") ? ("/" + std::string(dname)) : (path + "/" + dname);
        if (depth < 48) {
            auto child = scanRecursive(child_path, dname, root_dev, stay_on_fs, depth + 1, seen_hardlinks, progress);
            if (child) {
                node->allocated_bytes += child->allocated_bytes;
                node->apparent_bytes  += child->apparent_bytes;
                node->file_count      += child->file_count;
                node->dir_count       += child->dir_count;
                node->children.push_back(std::move(child));
            }
        }
    }
    closedir(dir);

    // Sort children largest-first so Sunburst & tree list are immediately ordered
    std::sort(node->children.begin(), node->children.end(),
              [](const std::shared_ptr<FsNode>& a, const std::shared_ptr<FsNode>& b) {
                  if (a->allocated_bytes != b->allocated_bytes) return a->allocated_bytes > b->allocated_bytes;
                  return a->name < b->name;
              });

    return node;
}

} // namespace

std::string DiskScanner::formatBytes(uint64_t bytes) {
    char buf[48];
    constexpr double KB = 1024.0;
    constexpr double MB = KB * 1024.0;
    constexpr double GB = MB * 1024.0;
    constexpr double TB = GB * 1024.0;
    double b = static_cast<double>(bytes);
    if (b >= TB)      std::snprintf(buf, sizeof(buf), "%.2f TB", b / TB);
    else if (b >= GB) std::snprintf(buf, sizeof(buf), "%.2f GB", b / GB);
    else if (b >= MB) std::snprintf(buf, sizeof(buf), "%.1f MB", b / MB);
    else if (b >= KB) std::snprintf(buf, sizeof(buf), "%.1f KB", b / KB);
    else              std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    return buf;
}

std::string DiskScanner::formatCount(uint64_t count) {
    std::string s = std::to_string(count);
    int n = static_cast<int>(s.size()) - 3;
    while (n > 0) {
        s.insert(static_cast<size_t>(n), ",");
        n -= 3;
    }
    return s;
}

std::vector<MountVolume> DiskScanner::listMountedVolumes() {
    std::vector<MountVolume> vols;
    std::ifstream ifs("/proc/mounts");
    if (!ifs.is_open()) return vols;

    std::unordered_set<uint64_t> seen_devs;
    std::string line;
    while (std::getline(ifs, line)) {
        std::istringstream iss(line);
        std::string dev, mnt, fstype;
        if (!(iss >> dev >> mnt >> fstype)) continue;
        if (isPseudoFs(fstype)) continue;
        mnt = unescapeMountPath(mnt);
        if (mnt.rfind("/snap/", 0) == 0 || mnt.rfind("/boot/efi", 0) == 0) continue;

        struct stat st{};
        if (stat(mnt.c_str(), &st) != 0) continue;
        if (!seen_devs.insert(static_cast<uint64_t>(st.st_dev)).second) continue;

        struct statvfs vfs{};
        if (statvfs(mnt.c_str(), &vfs) != 0 || vfs.f_blocks == 0) continue;

        uint64_t frsize = (vfs.f_frsize > 0) ? static_cast<uint64_t>(vfs.f_frsize)
                                             : static_cast<uint64_t>(vfs.f_bsize);
        uint64_t total = static_cast<uint64_t>(vfs.f_blocks) * frsize;
        uint64_t avail = static_cast<uint64_t>(vfs.f_bavail) * frsize;
        uint64_t free_all = static_cast<uint64_t>(vfs.f_bfree) * frsize;
        uint64_t used  = (total > free_all) ? (total - free_all) : 0ULL;

        MountVolume mv;
        mv.device      = dev;
        mv.mount_point = mnt;
        mv.fs_type     = fstype;
        mv.total_bytes = total;
        mv.used_bytes  = used;
        mv.avail_bytes = avail;
        mv.used_ratio  = (total > 0) ? std::clamp(static_cast<float>(used) / static_cast<float>(total), 0.0f, 1.0f) : 0.0f;

        if (mnt == "/") {
            mv.label = "System Root (/)";
        } else {
            fs::path p(mnt);
            mv.label = p.filename().string();
            if (mv.label.empty()) mv.label = mnt;
        }
        vols.push_back(std::move(mv));
    }

    return vols;
}

std::vector<std::pair<std::string, std::string>> DiskScanner::quickLocations() {
    std::vector<std::pair<std::string, std::string>> out;
    if (const char* home = std::getenv("HOME")) {
        std::string h(home);
        out.emplace_back("Home Folder", h);
        const char* subs[] = {"Downloads", "Documents", "Pictures", "Videos", ".cache"};
        const char* lbls[] = {"Downloads", "Documents", "Pictures", "Videos", "User Cache"};
        std::error_code ec;
        for (int i = 0; i < 5; ++i) {
            std::string p = h + "/" + subs[i];
            if (fs::is_directory(p, ec)) {
                out.emplace_back(lbls[i], std::move(p));
            }
        }
    }
    return out;
}

std::shared_ptr<FsNode> DiskScanner::scanDirectory(const std::string& root_path,
                                                   ScanProgress& progress,
                                                   bool stay_on_filesystem) {
    struct stat st{};
    if (lstat(root_path.c_str(), &st) != 0) return nullptr;

    std::string clean_path = root_path;
    while (clean_path.size() > 1 && clean_path.back() == '/') clean_path.pop_back();
    std::string name = (clean_path == "/") ? "/" : fs::path(clean_path).filename().string();
    if (name.empty()) name = clean_path;

    std::unordered_set<uint64_t> seen_hardlinks;
    seen_hardlinks.reserve(4096);
    return scanRecursive(clean_path, name, st.st_dev, stay_on_filesystem, 0, seen_hardlinks, progress);
}

bool DiskScanner::isProtectedPath(const std::string& path) {
    std::string p = path;
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    static const char* kProtected[] = {
        "/", "/bin", "/boot", "/dev", "/etc", "/home", "/lib", "/lib32", "/lib64",
        "/opt", "/proc", "/root", "/run", "/sbin", "/srv", "/sys", "/tmp", "/usr", "/var"
    };
    for (const char* pr : kProtected) {
        if (p == pr) return true;
    }
    if (const char* home = std::getenv("HOME")) {
        std::string h(home);
        while (h.size() > 1 && h.back() == '/') h.pop_back();
        if (p == h) return true;
    }
    return false;
}

TrashResult DiskScanner::moveToTrash(const std::string& path) {
    TrashResult res;
    if (isProtectedPath(path)) {
        res.message = "Protected system path cannot be moved to Trash.";
        return res;
    }
    const char* home = std::getenv("HOME");
    if (!home || home[0] == '\0') {
        res.message = "HOME directory not set.";
        return res;
    }

    std::error_code ec;
    fs::path src(path);
    if (!fs::exists(src, ec)) {
        res.message = "Path no longer exists.";
        return res;
    }

    fs::path trash_files = fs::path(home) / ".local/share/Trash/files";
    fs::path trash_info  = fs::path(home) / ".local/share/Trash/info";
    fs::create_directories(trash_files, ec);
    fs::create_directories(trash_info, ec);

    std::string base_name = src.filename().string();
    fs::path dst = trash_files / base_name;
    int suffix = 1;
    while (fs::exists(dst, ec)) {
        dst = trash_files / (base_name + "." + std::to_string(suffix++));
    }

    fs::rename(src, dst, ec);
    if (ec) {
        // Cross-device move fallback
        ec.clear();
        fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
        if (ec) {
            res.message = "Permission denied or cross-device error moving to Trash.";
            return res;
        }
        fs::remove_all(src, ec);
    }

    // Write FreeDesktop .trashinfo metadata
    std::time_t now = std::time(nullptr);
    std::tm tm_val{};
    localtime_r(&now, &tm_val);
    char tbuf[32];
    std::strftime(tbuf, sizeof(tbuf), "%Y-%m-%dT%H:%M:%S", &tm_val);

    fs::path info_file = trash_info / (dst.filename().string() + ".trashinfo");
    std::ofstream ofs(info_file);
    if (ofs.is_open()) {
        ofs << "[Trash Info]\n";
        ofs << "Path=" << urlEncodePath(path) << "\n";
        ofs << "DeletionDate=" << tbuf << "\n";
    }

    res.ok = true;
    res.message = "Moved '" + base_name + "' to Trash.";
    return res;
}

TrashResult DiskScanner::deletePermanently(const std::string& path) {
    TrashResult res;
    if (isProtectedPath(path)) {
        res.message = "Protected system path cannot be deleted.";
        return res;
    }
    std::error_code ec;
    fs::path p(path);
    std::string name = p.filename().string();
    fs::remove_all(p, ec);
    if (ec) {
        res.message = "Could not delete '" + name + "' (permission denied).";
        return res;
    }
    res.ok = true;
    res.message = "Permanently deleted '" + name + "'.";
    return res;
}

void DiskScanner::openInFileManager(const std::string& path) {
    std::error_code ec;
    fs::path target(path);
    if (!fs::is_directory(target, ec)) {
        target = target.parent_path();
    }
    const std::string dir = target.string();
    if (dir.empty()) return;

    // Double-fork detached launch so we never leak zombies or block UI
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        pid_t pid2 = fork();
        if (pid2 == 0) {
            if (access("/usr/bin/vaxp-files", X_OK) == 0) {
                execl("/usr/bin/vaxp-files", "vaxp-files", dir.c_str(), static_cast<char*>(nullptr));
            }
            execlp("vaxp-files", "vaxp-files", dir.c_str(), static_cast<char*>(nullptr));
            execlp("xdg-open", "xdg-open", dir.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        int status = 0;
        waitpid(pid, &status, 0);
    }
}

} // namespace vdu

