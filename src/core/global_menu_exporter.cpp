/// @file global_menu_exporter.cpp
/// @brief Sovereign D-Bus Global Menu exporter for VAXP Disk Usage Analyzer.

#include "core/global_menu_exporter.hpp"
#include "core/i18n.hpp"

#include <chrono>
#include <cstring>
#include <string>
#include <vector>

#if defined(VDU_HAS_DBUS) && VDU_HAS_DBUS
#include <dbus/dbus.h>
#endif

namespace vdu {

GlobalMenuExporter::~GlobalMenuExporter() {
    stop();
}

void GlobalMenuExporter::start(const GlobalMenuState& initial_state) {
    if (running_.exchange(true)) return;
    {
        std::lock_guard<std::mutex> lk(state_mu_);
        state_ = initial_state;
        revision_ = 1;
    }
    worker_ = std::thread([this]() { worker_loop(); });
}

void GlobalMenuExporter::stop() {
    if (!running_.exchange(false)) return;
    if (worker_.joinable()) worker_.join();
}

void GlobalMenuExporter::sync_state(const GlobalMenuState& state) {
    std::lock_guard<std::mutex> lk(state_mu_);
    if (state_ == state) return;
    state_ = state;
    ++revision_;
    layout_dirty_.store(true, std::memory_order_release);
}

std::vector<GlobalMenuAction> GlobalMenuExporter::take_pending_actions() {
    std::lock_guard<std::mutex> lk(state_mu_);
    std::vector<GlobalMenuAction> out;
    out.swap(pending_actions_);
    return out;
}

#if defined(VDU_HAS_DBUS) && VDU_HAS_DBUS

namespace {

constexpr const char* kMenuPath  = "/com/canonical/menu/disk_usage";
constexpr const char* kMenuIface = "com.canonical.dbusmenu";

struct MenuItem {
    int32_t id = 0;
    std::string label;
    bool enabled = true;
    bool separator = false;
    std::string toggle_type;
    int32_t toggle_state = -1;
    std::vector<std::string> shortcut;
    std::vector<MenuItem> children;
};

enum MenuId : int32_t {
    ID_ROOT = 0,
    ID_FILE = 1,
    ID_FILE_SCAN   = 10,
    ID_FILE_RESCAN = 11,
    ID_FILE_SEP    = 12,
    ID_FILE_QUIT   = 13,

    ID_VIEW          = 2,
    ID_VIEW_SIDEBAR  = 20,
    ID_VIEW_APPARENT = 21,
    ID_VIEW_SEP      = 22,
    ID_THEME_SYS     = 23,
    ID_THEME_LIGHT   = 24,
    ID_THEME_DARK    = 25,
    ID_THEME_LIVE    = 26,
};

MenuItem buildTree(const GlobalMenuState& st) {
    MenuItem root;
    root.id = ID_ROOT;

    MenuItem file_m;
    file_m.id = ID_FILE;
    file_m.label = i18n::tr("_File");
    file_m.children = {
        MenuItem{ID_FILE_SCAN,   i18n::tr("_Scan Folder..."), true, false, "", -1, {"Control", "o"}, {}},
        MenuItem{ID_FILE_RESCAN, i18n::tr("_Rescan"),         true, false, "", -1, {"Control", "r"}, {}},
        MenuItem{ID_FILE_SEP, "", true, true, "", -1, {}, {}},
        MenuItem{ID_FILE_QUIT,   i18n::tr("_Quit"),           true, false, "", -1, {"Control", "q"}, {}},
    };

    MenuItem view_m;
    view_m.id = ID_VIEW;
    view_m.label = i18n::tr("_View");
    view_m.children = {
        MenuItem{ID_VIEW_SIDEBAR,  i18n::tr("Show _Sidebar"),       true, false, "checkmark", st.show_sidebar ? 1 : 0, {"Control", "b"}, {}},
        MenuItem{ID_VIEW_APPARENT, i18n::tr("Show _Apparent Size"), true, false, "checkmark", st.apparent_size ? 1 : 0, {}, {}},
        MenuItem{ID_VIEW_SEP, "", true, true, "", -1, {}, {}},
        MenuItem{ID_THEME_SYS,   i18n::tr("Theme: System"), true, false, "radio", st.theme_mode == 0 ? 1 : 0, {}, {}},
        MenuItem{ID_THEME_LIGHT, i18n::tr("Theme: Light"),  true, false, "radio", st.theme_mode == 1 ? 1 : 0, {}, {}},
        MenuItem{ID_THEME_DARK,  i18n::tr("Theme: Dark"),   true, false, "radio", st.theme_mode == 2 ? 1 : 0, {}, {}},
        MenuItem{ID_THEME_LIVE,  i18n::tr("Theme: Live"),   true, false, "radio", st.theme_mode == 3 ? 1 : 0, {}, {}},
    };

    root.children = {std::move(file_m), std::move(view_m)};
    return root;
}

const MenuItem* findNode(const MenuItem& node, int32_t id) {
    if (node.id == id) return &node;
    for (const auto& c : node.children) {
        if (const auto* f = findNode(c, id)) return f;
    }
    return nullptr;
}

void appendDictStr(DBusMessageIter* dict, const char* key, const char* val) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void appendDictBool(DBusMessageIter* dict, const char* key, bool val) {
    DBusMessageIter entry, var;
    dbus_bool_t b = val ? TRUE : FALSE;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void appendDictInt32(DBusMessageIter* dict, const char* key, int32_t val) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "i", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void appendDictShortcut(DBusMessageIter* dict, const std::vector<std::string>& keys) {
    if (keys.empty()) return;
    DBusMessageIter entry, var, outer, inner;
    const char* key = "shortcut";
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "aas", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "as", &outer);
    dbus_message_iter_open_container(&outer, DBUS_TYPE_ARRAY, "s", &inner);
    for (const auto& k : keys) {
        const char* s = k.c_str();
        dbus_message_iter_append_basic(&inner, DBUS_TYPE_STRING, &s);
    }
    dbus_message_iter_close_container(&outer, &inner);
    dbus_message_iter_close_container(&var, &outer);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void appendMenuItem(DBusMessageIter* parent, const MenuItem& item, int depth) {
    DBusMessageIter st, props, kids;
    dbus_message_iter_open_container(parent, DBUS_TYPE_STRUCT, nullptr, &st);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &item.id);

    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &props);
    if (item.separator) {
        appendDictStr(&props, "type", "separator");
    } else if (item.id != ID_ROOT) {
        appendDictStr(&props, "label", item.label.c_str());
        appendDictBool(&props, "enabled", item.enabled);
        appendDictBool(&props, "visible", true);
        if (!item.toggle_type.empty()) {
            appendDictStr(&props, "toggle-type", item.toggle_type.c_str());
            appendDictInt32(&props, "toggle-state", item.toggle_state);
        }
        if (!item.shortcut.empty()) appendDictShortcut(&props, item.shortcut);
        if (!item.children.empty()) appendDictStr(&props, "children-display", "submenu");
    } else {
        appendDictStr(&props, "children-display", "submenu");
    }
    dbus_message_iter_close_container(&st, &props);

    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "v", &kids);
    if (depth != 0) {
        int next_depth = (depth < 0) ? -1 : (depth - 1);
        for (const auto& child : item.children) {
            DBusMessageIter v;
            dbus_message_iter_open_container(&kids, DBUS_TYPE_VARIANT, "(ia{sv}av)", &v);
            appendMenuItem(&v, child, next_depth);
            dbus_message_iter_close_container(&kids, &v);
        }
    }
    dbus_message_iter_close_container(&st, &kids);
    dbus_message_iter_close_container(parent, &st);
}

GlobalMenuAction mapIdToAction(int32_t id) {
    switch (id) {
        case ID_FILE_SCAN:     return GlobalMenuAction::ScanFolder;
        case ID_FILE_RESCAN:   return GlobalMenuAction::RescanCurrent;
        case ID_FILE_QUIT:     return GlobalMenuAction::QuitApp;
        case ID_VIEW_SIDEBAR:  return GlobalMenuAction::ToggleSidebar;
        case ID_VIEW_APPARENT: return GlobalMenuAction::ToggleApparentSize;
        case ID_THEME_SYS:     return GlobalMenuAction::ThemeSystem;
        case ID_THEME_LIGHT:   return GlobalMenuAction::ThemeLight;
        case ID_THEME_DARK:    return GlobalMenuAction::ThemeDark;
        case ID_THEME_LIVE:    return GlobalMenuAction::ThemeLive;
        default:               return GlobalMenuAction::None;
    }
}

void registerWithAppMenu(DBusConnection* conn, bool unregister = false) {
    DBusMessage* msg = dbus_message_new_method_call(
        "com.canonical.AppMenu.Registrar",
        "/com/canonical/AppMenu/Registrar",
        "com.canonical.AppMenu.Registrar",
        unregister ? "UnregisterWindow" : "RegisterWindow");
    if (!msg) return;
    dbus_uint32_t win_id = 0;
    const char* path = kMenuPath;
    if (unregister) {
        dbus_message_append_args(msg, DBUS_TYPE_UINT32, &win_id, DBUS_TYPE_INVALID);
    } else {
        dbus_message_append_args(msg, DBUS_TYPE_UINT32, &win_id, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID);
    }
    dbus_connection_send(conn, msg, nullptr);
    dbus_message_unref(msg);
}

} // namespace

void GlobalMenuExporter::worker_loop() {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection* conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!conn || dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        return;
    }
    dbus_connection_set_exit_on_disconnect(conn, FALSE);
    dbus_bus_request_name(conn, "org.vaxp.disk_usage", DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
    dbus_error_free(&err);
    registerWithAppMenu(conn, false);

    while (running_.load(std::memory_order_acquire)) {
        if (layout_dirty_.exchange(false, std::memory_order_acq_rel)) {
            uint32_t rev = 1;
            {
                std::lock_guard<std::mutex> lk(state_mu_);
                rev = revision_;
            }
            if (DBusMessage* sig = dbus_message_new_signal(kMenuPath, kMenuIface, "LayoutUpdated")) {
                dbus_int32_t parent = 0;
                dbus_message_append_args(sig, DBUS_TYPE_UINT32, &rev, DBUS_TYPE_INT32, &parent, DBUS_TYPE_INVALID);
                dbus_connection_send(conn, sig, nullptr);
                dbus_message_unref(sig);
            }
        }

        dbus_connection_read_write(conn, 40);
        while (DBusMessage* msg = dbus_connection_pop_message(conn)) {
            if (dbus_message_is_method_call(msg, kMenuIface, "GetLayout")) {
                int32_t parent_id = 0, depth = -1;
                DBusMessageIter args;
                if (dbus_message_iter_init(msg, &args) && dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT32) {
                    dbus_message_iter_get_basic(&args, &parent_id);
                    if (dbus_message_iter_next(&args) && dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT32) {
                        dbus_message_iter_get_basic(&args, &depth);
                    }
                }
                GlobalMenuState st;
                uint32_t rev = 1;
                {
                    std::lock_guard<std::mutex> lk(state_mu_);
                    st = state_;
                    rev = revision_;
                }
                MenuItem tree = buildTree(st);
                const MenuItem* node = findNode(tree, parent_id);
                if (!node) node = &tree;
                if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                    DBusMessageIter iter;
                    dbus_message_iter_init_append(reply, &iter);
                    dbus_message_iter_append_basic(&iter, DBUS_TYPE_UINT32, &rev);
                    appendMenuItem(&iter, *node, depth);
                    dbus_connection_send(conn, reply, nullptr);
                    dbus_message_unref(reply);
                }
            } else if (dbus_message_is_method_call(msg, kMenuIface, "Event")) {
                int32_t id = 0;
                const char* ev = nullptr;
                DBusMessageIter args;
                if (dbus_message_iter_init(msg, &args) && dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT32) {
                    dbus_message_iter_get_basic(&args, &id);
                    if (dbus_message_iter_next(&args) && dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_STRING) {
                        dbus_message_iter_get_basic(&args, &ev);
                    }
                }
                if (ev && std::strcmp(ev, "clicked") == 0) {
                    GlobalMenuAction act = mapIdToAction(id);
                    if (act != GlobalMenuAction::None) {
                        std::lock_guard<std::mutex> lk(state_mu_);
                        pending_actions_.push_back(act);
                    }
                }
                if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                    dbus_connection_send(conn, reply, nullptr);
                    dbus_message_unref(reply);
                }
            } else if (dbus_message_is_method_call(msg, kMenuIface, "AboutToShow")) {
                if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                    dbus_bool_t need = FALSE;
                    dbus_message_append_args(reply, DBUS_TYPE_BOOLEAN, &need, DBUS_TYPE_INVALID);
                    dbus_connection_send(conn, reply, nullptr);
                    dbus_message_unref(reply);
                }
            }
            dbus_message_unref(msg);
        }
        dbus_connection_flush(conn);
    }

    registerWithAppMenu(conn, true);
    dbus_connection_flush(conn);
    dbus_connection_close(conn);
    dbus_connection_unref(conn);
}

#else

void GlobalMenuExporter::worker_loop() {
    while (running_.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

#endif

} // namespace vdu

