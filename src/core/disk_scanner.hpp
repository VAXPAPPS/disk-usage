#pragma once
/// @file disk_scanner.hpp
/// @brief POSIX lstat/opendir hierarchical disk usage scanner with hardlink deduplication,
///        symlink & mount-boundary protection, /proc/mounts reader, and FreeDesktop Trash support.

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vdu {

struct MountVolume {
    std::string label;
    std::string device;
    std::string mount_point;
    std::string fs_type;
    uint64_t    total_bytes = 0;
    uint64_t    used_bytes  = 0;
    uint64_t    avail_bytes = 0;
    float       used_ratio  = 0.0f;
};

struct FsNode {
    std::string name;
    std::string full_path;
    bool        is_dir          = false;
    bool        unreadable      = false;
    uint64_t    allocated_bytes = 0; // actual disk blocks (st_blocks * 512)
    uint64_t    apparent_bytes  = 0; // logical st_size
    uint64_t    file_count      = 0;
    uint64_t    dir_count       = 0;
    uint64_t    mtime_epoch     = 0;
    std::vector<std::shared_ptr<FsNode>> children;

    [[nodiscard]] uint64_t displayBytes(bool apparent) const noexcept {
        return apparent ? apparent_bytes : (allocated_bytes > 0 ? allocated_bytes : apparent_bytes);
    }
};

struct ScanProgress {
    std::atomic<uint64_t> scanned_bytes{0};
    std::atomic<uint64_t> scanned_files{0};
    std::atomic<uint64_t> skipped_dirs{0};
    std::atomic<bool>     cancel{false};
};

struct TrashResult {
    bool        ok = false;
    std::string message;
};

class DiskScanner {
public:
    [[nodiscard]] static std::vector<MountVolume> listMountedVolumes();
    [[nodiscard]] static std::vector<std::pair<std::string, std::string>> quickLocations();

    [[nodiscard]] static std::shared_ptr<FsNode> scanDirectory(
        const std::string& root_path,
        ScanProgress& progress,
        bool stay_on_filesystem = true);

    [[nodiscard]] static bool isProtectedPath(const std::string& path);
    [[nodiscard]] static TrashResult moveToTrash(const std::string& path);
    [[nodiscard]] static TrashResult deletePermanently(const std::string& path);
    static void openInFileManager(const std::string& path);

    [[nodiscard]] static std::string formatBytes(uint64_t bytes);
    [[nodiscard]] static std::string formatCount(uint64_t count);
};

} // namespace vdu

