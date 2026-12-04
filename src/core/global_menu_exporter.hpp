#pragma once
/// @file global_menu_exporter.hpp
/// @brief Sovereign D-Bus Global Menu exporter (com.canonical.dbusmenu + com.canonical.AppMenu.Registrar)
///        for VAXP Clock.

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace vclock {

enum class GlobalMenuAction : uint16_t {
    None = 0,

    // File
    AddItem,
    ToggleEdit,
    QuitApp,

    // View
    TabWorldClock,
    TabAlarms,
    TabStopwatch,
    TabTimers,
    ThemeSystem,
    ThemeLight,
    ThemeDark,
    ThemeLive,
};

struct GlobalMenuState {
    int  current_tab = 0; // 0..3
    bool edit_mode   = false;
    int  theme_mode  = 0; // 0: System, 1: Light, 2: Dark, 3: Live

    [[nodiscard]] bool operator==(const GlobalMenuState& o) const noexcept = default;
};

class GlobalMenuExporter {
public:
    GlobalMenuExporter() = default;
    ~GlobalMenuExporter();

    GlobalMenuExporter(const GlobalMenuExporter&) = delete;
    GlobalMenuExporter& operator=(const GlobalMenuExporter&) = delete;

    void start(const GlobalMenuState& initial_state);
    void stop();
    void sync_state(const GlobalMenuState& state);
    [[nodiscard]] std::vector<GlobalMenuAction> take_pending_actions();

private:
    void worker_loop();

    std::atomic<bool> running_{false};
    std::atomic<bool> layout_dirty_{false};
    std::thread worker_;

    std::mutex state_mu_;
    GlobalMenuState state_{};
    uint32_t revision_{1};
    std::vector<GlobalMenuAction> pending_actions_;
};

} // namespace vclock

