/// @file global_menu_exporter.cpp
/// @brief Sovereign D-Bus Global Menu exporter implementation for VAXP Clock.

#include "core/global_menu_exporter.hpp"
#include "core/i18n.hpp"

#include <chrono>
#include <cstring>
#include <string>

#ifdef VCLOCK_HAS_DBUS
#include <dbus/dbus.h>
#endif

namespace vclock {

GlobalMenuExporter::~GlobalMenuExporter() {
    stop();
}

void GlobalMenuExporter::start(const GlobalMenuState& initial_state) {
#ifdef VCLOCK_HAS_DBUS
    if (running_.exchange(true)) return;
    {
        std::lock_guard<std::mutex> lk(state_mu_);
        state_ = initial_state;
        revision_ = 1;
    }
    worker_ = std::thread([this]() { worker_loop(); });
#else
    (void)initial_state;
#endif
}

void GlobalMenuExporter::stop() {
    if (!running_.exchange(false)) return;
    if (worker_.joinable()) {
        worker_.join();
    }
}

void GlobalMenuExporter::sync_state(const GlobalMenuState& state) {
#ifdef VCLOCK_HAS_DBUS
    std::lock_guard<std::mutex> lk(state_mu_);
    if (state_ == state) return;
    state_ = state;
    ++revision_;
    layout_dirty_.store(true, std::memory_order_release);
#else
    (void)state;
#endif
}

std::vector<GlobalMenuAction> GlobalMenuExporter::take_pending_actions() {
    std::lock_guard<std::mutex> lk(state_mu_);
    std::vector<GlobalMenuAction> out;
    out.swap(pending_actions_);
    return out;
}

#ifdef VCLOCK_HAS_DBUS
namespace {

constexpr const char* kMenuPath         = "/com/canonical/menu/clock";
constexpr const char* kDbusMenuIface    = "com.canonical.dbusmenu";
constexpr const char* kRegistrarService = "com.canonical.AppMenu.Registrar";
constexpr const char* kRegistrarPath    = "/com/canonical/AppMenu/Registrar";
constexpr const char* kRegistrarIface   = "com.canonical.AppMenu.Registrar";

struct MenuNode {
    int32_t id{0};
    std::string label;
    std::vector<std::string> shortcut_tokens;
    GlobalMenuAction action{GlobalMenuAction::None};
    bool separator{false};
    bool enabled{true};
    bool is_checkmark{false};
    bool checked{false};
    std::vector<MenuNode> children;
};

MenuNode make_item(int32_t id, std::string label, GlobalMenuAction act,
                   std::vector<std::string> shortcut = {},
                   bool enabled = true,
                   bool is_check = false, bool checked = false) {
    MenuNode n;
    n.id = id;
    n.label = std::move(label);
    n.action = act;
    n.shortcut_tokens = std::move(shortcut);
    n.enabled = enabled;
    n.is_checkmark = is_check;
    n.checked = checked;
    return n;
}

MenuNode make_sep(int32_t id) {
    MenuNode n;
    n.id = id;
    n.separator = true;
    return n;
}

MenuNode make_sub(int32_t id, std::string label, std::vector<MenuNode> kids) {
    MenuNode n;
    n.id = id;
    n.label = std::move(label);
    n.children = std::move(kids);
    return n;
}

MenuNode build_menu_tree(const GlobalMenuState& st) {
    using A = GlobalMenuAction;
    MenuNode root;
    root.id = 0;

    // 1. File
    root.children.push_back(make_sub(1, i18n::tr("File"), {
        make_item(101, i18n::tr("Add City / Alarm..."), A::AddItem,    {"Control", "N"}),
        make_item(102, i18n::tr("Edit Mode"),           A::ToggleEdit, {"Control", "E"}, true, true, st.edit_mode),
        make_sep(190),
        make_item(103, i18n::tr("Quit"),                A::QuitApp,    {"Control", "Q"}),
    }));

    // 2. View
    root.children.push_back(make_sub(2, i18n::tr("View"), {
        make_item(201, i18n::tr("World Clock"),        A::TabWorldClock, {"Control", "1"}, true, true, st.current_tab == 0),
        make_item(202, i18n::tr("Alarms"),             A::TabAlarms,     {"Control", "2"}, true, true, st.current_tab == 1),
        make_item(203, i18n::tr("Stopwatch"),          A::TabStopwatch,  {"Control", "3"}, true, true, st.current_tab == 2),
        make_item(204, i18n::tr("Timers"),             A::TabTimers,     {"Control", "4"}, true, true, st.current_tab == 3),
        make_sep(290),
        make_item(210, i18n::tr("Theme: System"),      A::ThemeSystem,   {}, true, true, st.theme_mode == 0),
        make_item(211, i18n::tr("Theme: Light"),       A::ThemeLight,    {}, true, true, st.theme_mode == 1),
        make_item(212, i18n::tr("Theme: Dark"),        A::ThemeDark,     {}, true, true, st.theme_mode == 2),
        make_item(213, i18n::tr("Theme: Live Monet"),  A::ThemeLive,     {}, true, true, st.theme_mode == 3),
    }));

    return root;
}

const MenuNode* find_node(const MenuNode& node, int32_t id) {
    if (node.id == id) return &node;
    for (const auto& c : node.children) {
        if (const MenuNode* found = find_node(c, id)) return found;
    }
    return nullptr;
}

void append_dict_string(DBusMessageIter* dict, const char* key, const char* val) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void append_dict_bool(DBusMessageIter* dict, const char* key, bool val) {
    DBusMessageIter entry, var;
    dbus_bool_t b = val ? TRUE : FALSE;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void append_dict_int32(DBusMessageIter* dict, const char* key, int32_t val) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "i", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void append_dict_shortcut(DBusMessageIter* dict, const std::vector<std::string>& tokens) {
    if (tokens.empty()) return;
    DBusMessageIter entry, var, outer, inner;
    const char* key = "shortcut";
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "aas", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "as", &outer);
    dbus_message_iter_open_container(&outer, DBUS_TYPE_ARRAY, "s", &inner);
    for (const auto& t : tokens) {
        const char* s = t.c_str();
        dbus_message_iter_append_basic(&inner, DBUS_TYPE_STRING, &s);
    }
    dbus_message_iter_close_container(&outer, &inner);
    dbus_message_iter_close_container(&var, &outer);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void append_menu_node(DBusMessageIter* out, const MenuNode& node, int depth) {
    DBusMessageIter st, dict, kids;
    dbus_message_iter_open_container(out, DBUS_TYPE_STRUCT, nullptr, &st);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &node.id);

    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &dict);
    if (node.separator) {
        append_dict_string(&dict, "type", "separator");
        append_dict_bool(&dict, "visible", true);
    } else if (node.id != 0) {
        append_dict_string(&dict, "label", node.label.c_str());
        append_dict_bool(&dict, "enabled", node.enabled);
        append_dict_bool(&dict, "visible", true);
        if (!node.children.empty()) {
            append_dict_string(&dict, "children-display", "submenu");
        }
        if (node.is_checkmark) {
            append_dict_string(&dict, "toggle-type", "checkmark");
            append_dict_int32(&dict, "toggle-state", node.checked ? 1 : 0);
        }
        append_dict_shortcut(&dict, node.shortcut_tokens);
    } else {
        append_dict_string(&dict, "children-display", "submenu");
    }
    dbus_message_iter_close_container(&st, &dict);

    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "v", &kids);
    if (depth != 0) {
        const int next_depth = (depth < 0) ? -1 : (depth - 1);
        for (const auto& child : node.children) {
            DBusMessageIter child_var;
            dbus_message_iter_open_container(&kids, DBUS_TYPE_VARIANT, "(ia{sv}av)", &child_var);
            append_menu_node(&child_var, child, next_depth);
            dbus_message_iter_close_container(&kids, &child_var);
        }
    }
    dbus_message_iter_close_container(&st, &kids);
    dbus_message_iter_close_container(out, &st);
}

void register_with_registrar(DBusConnection* conn) {
    if (!conn) return;
    DBusMessage* msg = dbus_message_new_method_call(
        kRegistrarService, kRegistrarPath, kRegistrarIface, "RegisterWindow");
    if (!msg) return;
    uint32_t win_id = 0;
    const char* path = kMenuPath;
    dbus_message_append_args(msg,
                             DBUS_TYPE_UINT32, &win_id,
                             DBUS_TYPE_OBJECT_PATH, &path,
                             DBUS_TYPE_INVALID);
    dbus_connection_send(conn, msg, nullptr);
    dbus_message_unref(msg);
    dbus_connection_flush(conn);
}

void unregister_from_registrar(DBusConnection* conn) {
    if (!conn) return;
    DBusMessage* msg = dbus_message_new_method_call(
        kRegistrarService, kRegistrarPath, kRegistrarIface, "UnregisterWindow");
    if (!msg) return;
    uint32_t win_id = 0;
    dbus_message_append_args(msg, DBUS_TYPE_UINT32, &win_id, DBUS_TYPE_INVALID);
    dbus_connection_send(conn, msg, nullptr);
    dbus_message_unref(msg);
    dbus_connection_flush(conn);
}

void emit_layout_updated(DBusConnection* conn, uint32_t rev) {
    if (!conn) return;
    DBusMessage* sig = dbus_message_new_signal(kMenuPath, kDbusMenuIface, "LayoutUpdated");
    if (!sig) return;
    int32_t parent_id = 0;
    dbus_message_append_args(sig,
                             DBUS_TYPE_UINT32, &rev,
                             DBUS_TYPE_INT32, &parent_id,
                             DBUS_TYPE_INVALID);
    dbus_connection_send(conn, sig, nullptr);
    dbus_message_unref(sig);
    dbus_connection_flush(conn);
}

constexpr const char* kIntrospectXml =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
    " \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "  <interface name=\"com.canonical.dbusmenu\">\n"
    "    <method name=\"GetLayout\">\n"
    "      <arg name=\"parentId\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"recursionDepth\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"propertyNames\" type=\"as\" direction=\"in\"/>\n"
    "      <arg name=\"revision\" type=\"u\" direction=\"out\"/>\n"
    "      <arg name=\"layout\" type=\"(ia{sv}av)\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"GetGroupProperties\">\n"
    "      <arg name=\"ids\" type=\"ai\" direction=\"in\"/>\n"
    "      <arg name=\"propertyNames\" type=\"as\" direction=\"in\"/>\n"
    "      <arg name=\"properties\" type=\"a(ia{sv})\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"GetProperty\">\n"
    "      <arg name=\"id\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"name\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"value\" type=\"v\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"Event\">\n"
    "      <arg name=\"id\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"eventId\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"data\" type=\"v\" direction=\"in\"/>\n"
    "      <arg name=\"timestamp\" type=\"u\" direction=\"in\"/>\n"
    "    </method>\n"
    "    <method name=\"AboutToShow\">\n"
    "      <arg name=\"id\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"needUpdate\" type=\"b\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <signal name=\"LayoutUpdated\">\n"
    "      <arg name=\"revision\" type=\"u\"/>\n"
    "      <arg name=\"parent\" type=\"i\"/>\n"
    "    </signal>\n"
    "    <property name=\"Version\" type=\"u\" access=\"read\"/>\n"
    "    <property name=\"Status\" type=\"s\" access=\"read\"/>\n"
    "  </interface>\n"
    "</node>\n";

} // namespace

void GlobalMenuExporter::worker_loop() {
    DBusError err;
    dbus_error_init(&err);

    DBusConnection* conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!conn || dbus_error_is_set(&err)) {
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
        if (conn) dbus_connection_unref(conn);
        return;
    }

    dbus_bus_add_match(conn,
                       "type='signal',interface='org.freedesktop.DBus',member='NameOwnerChanged',"
                       "arg0='com.canonical.AppMenu.Registrar'",
                       nullptr);
    dbus_connection_flush(conn);

    register_with_registrar(conn);
    auto last_rereg = std::chrono::steady_clock::now();

    while (running_.load(std::memory_order_acquire)) {
        if (layout_dirty_.exchange(false, std::memory_order_acq_rel)) {
            uint32_t rev = 1;
            {
                std::lock_guard<std::mutex> lk(state_mu_);
                rev = revision_;
            }
            emit_layout_updated(conn, rev);
        }

        auto now = std::chrono::steady_clock::now();
        if (now - last_rereg >= std::chrono::seconds(8)) {
            last_rereg = now;
            register_with_registrar(conn);
        }

        dbus_connection_read_write(conn, 50);

        while (DBusMessage* msg = dbus_connection_pop_message(conn)) {
            if (dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged")) {
                const char* name = nullptr;
                const char* old_o = nullptr;
                const char* new_o = nullptr;
                if (dbus_message_get_args(msg, nullptr,
                                          DBUS_TYPE_STRING, &name,
                                          DBUS_TYPE_STRING, &old_o,
                                          DBUS_TYPE_STRING, &new_o,
                                          DBUS_TYPE_INVALID) &&
                    new_o && *new_o) {
                    register_with_registrar(conn);
                }
                dbus_message_unref(msg);
                continue;
            }

            if (dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_METHOD_CALL) {
                dbus_message_unref(msg);
                continue;
            }

            const char* path   = dbus_message_get_path(msg);
            const char* iface  = dbus_message_get_interface(msg);
            const char* member = dbus_message_get_member(msg);

            if (!path || std::strcmp(path, kMenuPath) != 0) {
                dbus_message_unref(msg);
                continue;
            }

            if (iface && std::strcmp(iface, "org.freedesktop.DBus.Introspectable") == 0 &&
                member && std::strcmp(member, "Introspect") == 0) {
                DBusMessage* reply = dbus_message_new_method_return(msg);
                if (reply) {
                    const char* xml = kIntrospectXml;
                    dbus_message_append_args(reply, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
                    dbus_connection_send(conn, reply, nullptr);
                    dbus_message_unref(reply);
                }
            } else if (iface && std::strcmp(iface, "org.freedesktop.DBus.Properties") == 0 &&
                       member && std::strcmp(member, "Get") == 0) {
                const char* prop_iface = nullptr;
                const char* prop_name  = nullptr;
                if (dbus_message_get_args(msg, nullptr,
                                          DBUS_TYPE_STRING, &prop_iface,
                                          DBUS_TYPE_STRING, &prop_name,
                                          DBUS_TYPE_INVALID)) {
                    DBusMessage* reply = dbus_message_new_method_return(msg);
                    if (reply) {
                        DBusMessageIter it, var;
                        dbus_message_iter_init_append(reply, &it);
                        if (prop_name && std::strcmp(prop_name, "Version") == 0) {
                            uint32_t ver = 3;
                            dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "u", &var);
                            dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &ver);
                            dbus_message_iter_close_container(&it, &var);
                        } else {
                            const char* status = "normal";
                            dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
                            dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &status);
                            dbus_message_iter_close_container(&it, &var);
                        }
                        dbus_connection_send(conn, reply, nullptr);
                        dbus_message_unref(reply);
                    }
                }
            } else if (iface && std::strcmp(iface, kDbusMenuIface) == 0 && member) {
                GlobalMenuState st;
                uint32_t rev = 1;
                {
                    std::lock_guard<std::mutex> lk(state_mu_);
                    st = state_;
                    rev = revision_;
                }
                MenuNode tree = build_menu_tree(st);

                if (std::strcmp(member, "GetLayout") == 0) {
                    int32_t parent_id = 0;
                    int32_t depth = -1;
                    DBusMessageIter args;
                    if (dbus_message_iter_init(msg, &args)) {
                        if (dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT32)
                            dbus_message_iter_get_basic(&args, &parent_id);
                        if (dbus_message_iter_next(&args) &&
                            dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT32)
                            dbus_message_iter_get_basic(&args, &depth);
                    }
                    const MenuNode* target = find_node(tree, parent_id);
                    if (!target) target = &tree;

                    DBusMessage* reply = dbus_message_new_method_return(msg);
                    if (reply) {
                        DBusMessageIter it;
                        dbus_message_iter_init_append(reply, &it);
                        dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &rev);
                        append_menu_node(&it, *target, depth);
                        dbus_connection_send(conn, reply, nullptr);
                        dbus_message_unref(reply);
                    }
                } else if (std::strcmp(member, "AboutToShow") == 0) {
                    DBusMessage* reply = dbus_message_new_method_return(msg);
                    if (reply) {
                        dbus_bool_t need_update = FALSE;
                        dbus_message_append_args(reply, DBUS_TYPE_BOOLEAN, &need_update, DBUS_TYPE_INVALID);
                        dbus_connection_send(conn, reply, nullptr);
                        dbus_message_unref(reply);
                    }
                } else if (std::strcmp(member, "Event") == 0) {
                    int32_t id = 0;
                    const char* event_id = nullptr;
                    DBusMessageIter args;
                    if (dbus_message_iter_init(msg, &args)) {
                        if (dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT32)
                            dbus_message_iter_get_basic(&args, &id);
                        if (dbus_message_iter_next(&args) &&
                            dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_STRING)
                            dbus_message_iter_get_basic(&args, &event_id);
                    }
                    if (event_id && std::strcmp(event_id, "clicked") == 0) {
                        if (const MenuNode* target = find_node(tree, id)) {
                            if (target->action != GlobalMenuAction::None && target->enabled) {
                                std::lock_guard<std::mutex> lk(state_mu_);
                                pending_actions_.push_back(target->action);
                            }
                        }
                    }
                    DBusMessage* reply = dbus_message_new_method_return(msg);
                    if (reply) {
                        dbus_connection_send(conn, reply, nullptr);
                        dbus_message_unref(reply);
                    }
                } else if (std::strcmp(member, "GetGroupProperties") == 0) {
                    DBusMessage* reply = dbus_message_new_method_return(msg);
                    if (reply) {
                        DBusMessageIter it, arr;
                        dbus_message_iter_init_append(reply, &it);
                        dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "(ia{sv})", &arr);
                        dbus_message_iter_close_container(&it, &arr);
                        dbus_connection_send(conn, reply, nullptr);
                        dbus_message_unref(reply);
                    }
                }
            }

            dbus_connection_flush(conn);
            dbus_message_unref(msg);
        }
    }

    unregister_from_registrar(conn);
    dbus_connection_close(conn);
    dbus_connection_unref(conn);
}
#else
void GlobalMenuExporter::worker_loop() {}
#endif

} // namespace vclock

