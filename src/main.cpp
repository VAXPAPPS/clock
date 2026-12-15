/// @file main.cpp
/// @brief VAXP Clock — ENKI C++20 Sovereign Application Entrypoint with
///        conditional headless background alarm/timer daemon & System Tray Icon.

#include "core/clock_engine.hpp"
#include "core/i18n.hpp"
#include "core/tray_icon.hpp"
#include "enki/app/app.hpp"
#include "enki/rendering/color.hpp"
#include "ui/clock_app.hpp"

#include <chrono>
#include <ctime>
#include <memory>
#include <thread>

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    vclock::i18n::initialize();

    auto store = std::make_shared<vclock::ClockStateStore>();
    store->cities = vclock::ClockEngine::defaultCities();
    // Sample alarms start disabled so closing the app without setting an active alarm exits normally
    store->alarms = {
        {1, 6, 30, vclock::i18n::tr("Wake Up"),   vclock::i18n::tr("Weekdays"),  false, -1},
        {2, 8,  0, vclock::i18n::tr("Standup"),   vclock::i18n::tr("Mon–Fri"),   false, -1},
        {3, 22, 0, vclock::i18n::tr("Wind Down"), vclock::i18n::tr("Every day"), false, -1},
    };

    enki::AppConfig config;
    config.title       = vclock::i18n::tr("Clock");
    config.width       = 920;
    config.height      = 640;
    config.resizable   = true;
    config.enable_csd  = true;
    config.enable_blur = true;
    config.app_id      = "org.vaxp.clock";
    config.clear_color = enki::Colors::Transparent;

    while (true) {
        store->force_quit = false;
        int rc = enki::runApp(std::make_shared<vclock::ClockApp>(store), config);

        // Normal exit when user explicitly chose Quit or has no active alarms / running timers
        if (store->force_quit || !store->hasActiveBackgroundWork()) {
            return rc;
        }

        // UI window is now completely closed; keep lightweight logic engine alive with System Tray Icon
        vclock::TrayIcon tray;
        tray.start(store->trayStatusSummary());

        bool reopen_ui = false;
        while (true) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));

            // 1. Check Tray Icon actions (left-click / Open Clock / Quit Clock)
            auto ev = tray.takeEvent();
            if (ev == vclock::TrayEvent::OpenWindow) {
                reopen_ui = true;
                break;
            }
            if (ev == vclock::TrayEvent::QuitApp) {
                reopen_ui = false;
                break;
            }

            // 2. Check active Alarms against wall clock
            {
                std::time_t tnow = std::time(nullptr);
                struct tm ltm{};
                localtime_r(&tnow, &ltm);
                int day_min = ltm.tm_yday * 1440 + ltm.tm_hour * 60 + ltm.tm_min;
                for (auto& a : store->alarms) {
                    if (a.enabled && a.hour_24 == ltm.tm_hour && a.minute == ltm.tm_min &&
                        a.last_triggered_day_min != day_min) {
                        a.last_triggered_day_min = day_min;
                        store->ringing_alarm_label = a.label;
                        store->last_tab = 1; // Open directly to Alarms tab
                        vclock::ClockEngine::sendDesktopAlert(vclock::i18n::tr("VAXP Clock — Alarm"), a.label);
                        vclock::ClockEngine::startRingtone();
                        reopen_ui = true;
                        break;
                    }
                }
                if (reopen_ui) break;
            }

            // 3. Tick active Countdown Timer
            if (store->timer_running) {
                auto now = std::chrono::steady_clock::now();
                double dt = std::chrono::duration<double>(now - store->timer_last_tp).count();
                store->timer_last_tp = now;
                store->timer_rem_sec = std::max(0.0, store->timer_rem_sec - std::max(0.0, dt));
                if (store->timer_rem_sec <= 0.001) {
                    store->timer_rem_sec  = 0.0;
                    store->timer_running  = false;
                    store->timer_finished = true;
                    store->last_tab       = 3; // Open directly to Timers tab
                    vclock::ClockEngine::sendDesktopAlert("VAXP Clock — Timer Done", "Your countdown timer has finished.");
                    vclock::ClockEngine::startRingtone();
                    reopen_ui = true;
                    break;
                }
            }

            tray.updateStatus(store->trayStatusSummary());

            // If no active background work remains, exit cleanly
            if (!store->hasActiveBackgroundWork()) {
                reopen_ui = false;
                break;
            }
        }

        tray.stop();
        if (!reopen_ui) {
            vclock::ClockEngine::stopRingtone();
            return 0;
        }
    }
}
