#pragma once
/// @file tray_icon.hpp
/// @brief Native D-Bus System Tray Icon (org.kde.StatusNotifierItem + com.canonical.dbusmenu)
///        for VAXP Clock headless background mode.

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace vclock {

enum class TrayEvent : uint8_t {
    None = 0,
    OpenWindow,
    QuitApp,
};

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    void start(const std::string& initial_status);
    void stop();
    void updateStatus(const std::string& status_text);
    [[nodiscard]] TrayEvent takeEvent();

private:
    void workerLoop();

    std::atomic<bool> running_{false};
    std::atomic<bool> tooltip_dirty_{false};
    std::thread worker_;

    std::mutex mu_;
    std::string status_text_{"Clock running in background"};
    uint32_t menu_rev_{1};
    TrayEvent pending_event_{TrayEvent::None};
};

} // namespace vclock

