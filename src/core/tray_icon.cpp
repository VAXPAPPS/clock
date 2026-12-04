/// @file tray_icon.cpp
/// @brief Native D-Bus System Tray Icon (org.kde.StatusNotifierItem + com.canonical.dbusmenu).

#include "core/tray_icon.hpp"

#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

#ifdef VCLOCK_HAS_DBUS
#include <dbus/dbus.h>
#endif

namespace vclock {

TrayIcon::~TrayIcon() {
    stop();
}

void TrayIcon::start(const std::string& initial_status) {
#ifdef VCLOCK_HAS_DBUS
    if (running_.exchange(true)) return;
    {
        std::lock_guard<std::mutex> lk(mu_);
        status_text_ = initial_status;
        pending_event_ = TrayEvent::None;
        menu_rev_ = 1;
    }
    worker_ = std::thread([this]() { workerLoop(); });
#else
    (void)initial_status;
#endif
}

void TrayIcon::stop() {
    if (!running_.exchange(false)) return;
    if (worker_.joinable()) {
        worker_.join();
    }
}

void TrayIcon::updateStatus(const std::string& status_text) {
#ifdef VCLOCK_HAS_DBUS
    std::lock_guard<std::mutex> lk(mu_);
    if (status_text_ == status_text) return;
    status_text_ = status_text;
    ++menu_rev_;
    tooltip_dirty_.store(true, std::memory_order_release);
#else
    (void)status_text;
#endif
}

TrayEvent TrayIcon::takeEvent() {
    std::lock_guard<std::mutex> lk(mu_);
    TrayEvent e = pending_event_;
    pending_event_ = TrayEvent::None;
    return e;
}

#ifdef VCLOCK_HAS_DBUS
namespace {

constexpr const char* kSniPath       = "/StatusNotifierItem";
constexpr const char* kSniIface      = "org.kde.StatusNotifierItem";
constexpr const char* kWatcherSvc    = "org.kde.StatusNotifierWatcher";
constexpr const char* kWatcherPath   = "/StatusNotifierWatcher";
constexpr const char* kWatcherIface  = "org.kde.StatusNotifierWatcher";
constexpr const char* kTrayMenuPath  = "/com/canonical/menu/clock_tray";
constexpr const char* kDbusMenuIface = "com.canonical.dbusmenu";

/// Generates a crisp 24x24 network-byte-order ARGB32 clock dial icon for StatusNotifierItem::IconPixmap.
const std::vector<uint8_t>& buildClockPixmapARGB32() {
    static const std::vector<uint8_t> kPix = []() {
        constexpr int W = 24;
        constexpr int H = 24;
        std::vector<uint8_t> buf(static_cast<size_t>(W * H * 4), 0);

        auto blendPx = [&](int x, int y, uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
            if (x < 0 || x >= W || y < 0 || y >= H) return;
            size_t idx = static_cast<size_t>((y * W + x) * 4);
            // StatusNotifierItem IconPixmap uses big-endian ARGB32: [A, R, G, B]
            if (a >= buf[idx]) {
                buf[idx + 0] = a;
                buf[idx + 1] = r;
                buf[idx + 2] = g;
                buf[idx + 3] = b;
            }
        };

        const float cx = 11.5f;
        const float cy = 11.5f;

        // Dial background + crisp outer ring
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                float dx = static_cast<float>(x) - cx;
                float dy = static_cast<float>(y) - cy;
                float dist = std::hypot(dx, dy);
                if (dist <= 10.6f && dist >= 8.4f) {
                    float aa = 1.0f - std::max(0.0f, dist - 9.6f);
                    uint8_t a = static_cast<uint8_t>(std::clamp(aa * 255.0f, 0.0f, 255.0f));
                    blendPx(x, y, a, 240, 244, 248);
                } else if (dist < 8.4f) {
                    blendPx(x, y, 220, 28, 34, 48);
                }
            }
        }

        // Hour hand (pointing ~10 o'clock) & Minute hand (pointing ~2 o'clock)
        auto drawSeg = [&](float x0, float y0, float x1, float y1, uint8_t r, uint8_t g, uint8_t b) {
            for (int i = 0; i <= 24; ++i) {
                float t = static_cast<float>(i) / 24.0f;
                int px = static_cast<int>(std::lround(x0 + (x1 - x0) * t));
                int py = static_cast<int>(std::lround(y0 + (y1 - y0) * t));
                blendPx(px, py, 255, r, g, b);
            }
        };
        drawSeg(cx, cy, cx - 4.0f, cy - 3.2f, 255, 255, 255); // Hour hand
        drawSeg(cx, cy, cx + 4.8f, cy - 4.2f, 255, 149, 0);   // Orange minute/accent hand
        blendPx(11, 11, 255, 255, 149, 0);
        blendPx(12, 11, 255, 255, 149, 0);
        blendPx(11, 12, 255, 255, 149, 0);
        blendPx(12, 12, 255, 255, 149, 0);
        return buf;
    }();
    return kPix;
}

void appendStringVariant(DBusMessageIter* it, const char* s) {
    DBusMessageIter var;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &s);
    dbus_message_iter_close_container(it, &var);
}

void appendBoolVariant(DBusMessageIter* it, bool v) {
    DBusMessageIter var;
    dbus_bool_t b = v ? TRUE : FALSE;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "b", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
    dbus_message_iter_close_container(it, &var);
}

void appendObjectPathVariant(DBusMessageIter* it, const char* path) {
    DBusMessageIter var;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "o", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_OBJECT_PATH, &path);
    dbus_message_iter_close_container(it, &var);
}

void appendPixmapArray(DBusMessageIter* parent) {
    DBusMessageIter arr, st, bytes;
    const auto& pix = buildClockPixmapARGB32();
    dbus_message_iter_open_container(parent, DBUS_TYPE_ARRAY, "(iiay)", &arr);
    dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, nullptr, &st);
    int32_t w = 24, h = 24;
    dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &w);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &h);
    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "y", &bytes);
    const uint8_t* ptr = pix.data();
    dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &ptr, static_cast<int>(pix.size()));
    dbus_message_iter_close_container(&st, &bytes);
    dbus_message_iter_close_container(&arr, &st);
    dbus_message_iter_close_container(parent, &arr);
}

void appendPixmapVariant(DBusMessageIter* it) {
    DBusMessageIter var;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "a(iiay)", &var);
    appendPixmapArray(&var);
    dbus_message_iter_close_container(it, &var);
}

void appendEmptyPixmapVariant(DBusMessageIter* it) {
    DBusMessageIter var, arr;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "a(iiay)", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "(iiay)", &arr);
    dbus_message_iter_close_container(&var, &arr);
    dbus_message_iter_close_container(it, &var);
}

void appendTooltipVariant(DBusMessageIter* it, const std::string& status_text) {
    DBusMessageIter var, st, empty_arr;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "(sa(iiay)ss)", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_STRUCT, nullptr, &st);
    const char* icon_name = "preferences-system-time";
    const char* title = "VAXP Clock";
    const char* desc  = status_text.c_str();
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &icon_name);
    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "(iiay)", &empty_arr);
    dbus_message_iter_close_container(&st, &empty_arr);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &title);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &desc);
    dbus_message_iter_close_container(&var, &st);
    dbus_message_iter_close_container(it, &var);
}

void appendDictEntryStr(DBusMessageIter* dict, const char* k, const char* v) {
    DBusMessageIter e;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &e);
    dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &k);
    appendStringVariant(&e, v);
    dbus_message_iter_close_container(dict, &e);
}

void appendDictEntryBool(DBusMessageIter* dict, const char* k, bool v) {
    DBusMessageIter e;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &e);
    dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &k);
    appendBoolVariant(&e, v);
    dbus_message_iter_close_container(dict, &e);
}

void registerWithWatcher(DBusConnection* conn) {
    if (!conn) return;
    DBusMessage* msg = dbus_message_new_method_call(
        kWatcherSvc, kWatcherPath, kWatcherIface, "RegisterStatusNotifierItem");
    if (!msg) return;
    const char* svc = kSniPath;
    dbus_message_append_args(msg, DBUS_TYPE_STRING, &svc, DBUS_TYPE_INVALID);
    dbus_connection_send(conn, msg, nullptr);
    dbus_message_unref(msg);
    dbus_connection_flush(conn);
}

void emitSniSignal(DBusConnection* conn, const char* signal_name) {
    if (!conn) return;
    DBusMessage* sig = dbus_message_new_signal(kSniPath, kSniIface, signal_name);
    if (!sig) return;
    dbus_connection_send(conn, sig, nullptr);
    dbus_message_unref(sig);
    dbus_connection_flush(conn);
}

void appendMenuItem(DBusMessageIter* kids, int32_t id, const char* label, bool enabled, bool separator) {
    DBusMessageIter child_var, st, dict, sub;
    dbus_message_iter_open_container(kids, DBUS_TYPE_VARIANT, "(ia{sv}av)", &child_var);
    dbus_message_iter_open_container(&child_var, DBUS_TYPE_STRUCT, nullptr, &st);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &id);

    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &dict);
    if (separator) {
        appendDictEntryStr(&dict, "type", "separator");
        appendDictEntryBool(&dict, "visible", true);
    } else {
        appendDictEntryStr(&dict, "label", label);
        appendDictEntryBool(&dict, "enabled", enabled);
        appendDictEntryBool(&dict, "visible", true);
    }
    dbus_message_iter_close_container(&st, &dict);

    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "v", &sub);
    dbus_message_iter_close_container(&st, &sub);
    dbus_message_iter_close_container(&child_var, &st);
    dbus_message_iter_close_container(kids, &child_var);
}

} // namespace

void TrayIcon::workerLoop() {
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
                       "arg0='org.kde.StatusNotifierWatcher'",
                       nullptr);
    dbus_connection_flush(conn);

    registerWithWatcher(conn);
    auto last_rereg = std::chrono::steady_clock::now();

    while (running_.load(std::memory_order_acquire)) {
        if (tooltip_dirty_.exchange(false, std::memory_order_acq_rel)) {
            emitSniSignal(conn, "NewToolTip");
        }

        auto now = std::chrono::steady_clock::now();
        if (now - last_rereg >= std::chrono::seconds(10)) {
            last_rereg = now;
            registerWithWatcher(conn);
        }

        dbus_connection_read_write(conn, 60);

        while (DBusMessage* msg = dbus_connection_pop_message(conn)) {
            if (dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged")) {
                const char* n = nullptr;
                const char* o = nullptr;
                const char* nw = nullptr;
                if (dbus_message_get_args(msg, nullptr,
                                          DBUS_TYPE_STRING, &n,
                                          DBUS_TYPE_STRING, &o,
                                          DBUS_TYPE_STRING, &nw,
                                          DBUS_TYPE_INVALID) &&
                    nw && *nw) {
                    registerWithWatcher(conn);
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

            std::string status_copy;
            uint32_t rev_copy = 1;
            {
                std::lock_guard<std::mutex> lk(mu_);
                status_copy = status_text_;
                rev_copy    = menu_rev_;
            }

            // ── StatusNotifierItem Object ──
            if (path && std::strcmp(path, kSniPath) == 0) {
                if (iface && std::strcmp(iface, "org.freedesktop.DBus.Properties") == 0 && member) {
                    if (std::strcmp(member, "Get") == 0) {
                        const char* piface = nullptr;
                        const char* pname  = nullptr;
                        if (dbus_message_get_args(msg, nullptr,
                                                  DBUS_TYPE_STRING, &piface,
                                                  DBUS_TYPE_STRING, &pname,
                                                  DBUS_TYPE_INVALID) && pname) {
                            DBusMessage* reply = dbus_message_new_method_return(msg);
                            if (reply) {
                                DBusMessageIter it;
                                dbus_message_iter_init_append(reply, &it);
                                if (std::strcmp(pname, "Category") == 0)        appendStringVariant(&it, "ApplicationStatus");
                                else if (std::strcmp(pname, "Id") == 0)         appendStringVariant(&it, "org.vaxp.clock");
                                else if (std::strcmp(pname, "Title") == 0)      appendStringVariant(&it, "Clock");
                                else if (std::strcmp(pname, "Status") == 0)     appendStringVariant(&it, "Active");
                                else if (std::strcmp(pname, "IconName") == 0)   appendStringVariant(&it, "preferences-system-time");
                                else if (std::strcmp(pname, "IconPixmap") == 0) appendPixmapVariant(&it);
                                else if (std::strcmp(pname, "AttentionIconPixmap") == 0) appendEmptyPixmapVariant(&it);
                                else if (std::strcmp(pname, "OverlayIconPixmap") == 0)   appendEmptyPixmapVariant(&it);
                                else if (std::strcmp(pname, "ItemIsMenu") == 0) appendBoolVariant(&it, false);
                                else if (std::strcmp(pname, "Menu") == 0)       appendObjectPathVariant(&it, kTrayMenuPath);
                                else if (std::strcmp(pname, "ToolTip") == 0)    appendTooltipVariant(&it, status_copy);
                                else if (std::strcmp(pname, "WindowId") == 0) {
                                    DBusMessageIter var;
                                    uint32_t wid = 0;
                                    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "u", &var);
                                    dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &wid);
                                    dbus_message_iter_close_container(&it, &var);
                                } else {
                                    appendStringVariant(&it, "");
                                }
                                dbus_connection_send(conn, reply, nullptr);
                                dbus_message_unref(reply);
                            }
                        }
                    } else if (std::strcmp(member, "GetAll") == 0) {
                        DBusMessage* reply = dbus_message_new_method_return(msg);
                        if (reply) {
                            DBusMessageIter it, dict;
                            dbus_message_iter_init_append(reply, &it);
                            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
                            appendDictEntryStr(&dict, "Category", "ApplicationStatus");
                            appendDictEntryStr(&dict, "Id", "org.vaxp.clock");
                            appendDictEntryStr(&dict, "Title", "Clock");
                            appendDictEntryStr(&dict, "Status", "Active");
                            appendDictEntryStr(&dict, "IconName", "preferences-system-time");
                            appendDictEntryBool(&dict, "ItemIsMenu", false);
                            {
                                DBusMessageIter e;
                                const char* k = "IconPixmap";
                                dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &e);
                                dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &k);
                                appendPixmapVariant(&e);
                                dbus_message_iter_close_container(&dict, &e);
                            }
                            {
                                DBusMessageIter e;
                                const char* k = "Menu";
                                dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &e);
                                dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &k);
                                appendObjectPathVariant(&e, kTrayMenuPath);
                                dbus_message_iter_close_container(&dict, &e);
                            }
                            {
                                DBusMessageIter e;
                                const char* k = "ToolTip";
                                dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &e);
                                dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &k);
                                appendTooltipVariant(&e, status_copy);
                                dbus_message_iter_close_container(&dict, &e);
                            }
                            dbus_message_iter_close_container(&it, &dict);
                            dbus_connection_send(conn, reply, nullptr);
                            dbus_message_unref(reply);
                        }
                    }
                } else if (iface && std::strcmp(iface, kSniIface) == 0 && member) {
                    if (std::strcmp(member, "Activate") == 0 ||
                        std::strcmp(member, "SecondaryActivate") == 0) {
                        std::lock_guard<std::mutex> lk(mu_);
                        pending_event_ = TrayEvent::OpenWindow;
                    }
                    DBusMessage* reply = dbus_message_new_method_return(msg);
                    if (reply) {
                        dbus_connection_send(conn, reply, nullptr);
                        dbus_message_unref(reply);
                    }
                }
            }
            // ── Tray Context Menu (com.canonical.dbusmenu) ──
            else if (path && std::strcmp(path, kTrayMenuPath) == 0 &&
                     iface && std::strcmp(iface, kDbusMenuIface) == 0 && member) {
                if (std::strcmp(member, "GetLayout") == 0) {
                    DBusMessage* reply = dbus_message_new_method_return(msg);
                    if (reply) {
                        DBusMessageIter it, st, dict, kids;
                        dbus_message_iter_init_append(reply, &it);
                        dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &rev_copy);

                        int32_t root_id = 0;
                        dbus_message_iter_open_container(&it, DBUS_TYPE_STRUCT, nullptr, &st);
                        dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &root_id);
                        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &dict);
                        appendDictEntryStr(&dict, "children-display", "submenu");
                        dbus_message_iter_close_container(&st, &dict);

                        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "v", &kids);
                        appendMenuItem(&kids, 1, status_copy.c_str(), false, false);
                        appendMenuItem(&kids, 2, "", true, true);
                        appendMenuItem(&kids, 3, "Open Clock", true, false);
                        appendMenuItem(&kids, 4, "Quit Clock", true, false);
                        dbus_message_iter_close_container(&st, &kids);
                        dbus_message_iter_close_container(&it, &st);

                        dbus_connection_send(conn, reply, nullptr);
                        dbus_message_unref(reply);
                    }
                } else if (std::strcmp(member, "Event") == 0) {
                    int32_t id = 0;
                    const char* ev = nullptr;
                    DBusMessageIter args;
                    if (dbus_message_iter_init(msg, &args)) {
                        if (dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT32)
                            dbus_message_iter_get_basic(&args, &id);
                        if (dbus_message_iter_next(&args) &&
                            dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_STRING)
                            dbus_message_iter_get_basic(&args, &ev);
                    }
                    if (ev && std::strcmp(ev, "clicked") == 0) {
                        std::lock_guard<std::mutex> lk(mu_);
                        if (id == 3) pending_event_ = TrayEvent::OpenWindow;
                        else if (id == 4) pending_event_ = TrayEvent::QuitApp;
                    }
                    DBusMessage* reply = dbus_message_new_method_return(msg);
                    if (reply) {
                        dbus_connection_send(conn, reply, nullptr);
                        dbus_message_unref(reply);
                    }
                } else if (std::strcmp(member, "AboutToShow") == 0) {
                    DBusMessage* reply = dbus_message_new_method_return(msg);
                    if (reply) {
                        dbus_bool_t upd = FALSE;
                        dbus_message_append_args(reply, DBUS_TYPE_BOOLEAN, &upd, DBUS_TYPE_INVALID);
                        dbus_connection_send(conn, reply, nullptr);
                        dbus_message_unref(reply);
                    }
                }
            }

            dbus_connection_flush(conn);
            dbus_message_unref(msg);
        }
    }

    dbus_connection_close(conn);
    dbus_connection_unref(conn);
}
#else
void TrayIcon::workerLoop() {}
#endif

} // namespace vclock

