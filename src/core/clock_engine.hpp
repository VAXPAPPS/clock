#pragma once
/// @file clock_engine.hpp
/// @brief Core time, world clock, alarm, stopwatch, and countdown timer engine for VAXP Clock.

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace vclock {

struct WorldCity {
    std::string name;
    std::string region;
    int utc_offset_minutes = 0; ///< Offset from UTC in minutes (e.g. +180 for UTC+3)
};

enum class DayPhase : uint8_t {
    Night = 0, ///< 19:00 .. 04:59
    Dawn,      ///< 05:00 .. 06:59
    Day,       ///< 07:00 .. 16:59
    Dusk,      ///< 17:00 .. 18:59
};

struct CityTimeSnapshot {
    int    hour_24    = 0;
    int    hour_12    = 12;
    int    minute     = 0;
    int    second     = 0;
    double sub_second = 0.0; ///< 0.0 .. 1.0 for continuous smooth hand sweep
    bool   is_pm      = false;
    bool   is_night   = false;
    DayPhase phase    = DayPhase::Day;
    std::string digital_time;   ///< e.g. "7:54"
    std::string am_pm;          ///< "AM" or "PM"
    std::string offset_label;   ///< e.g. "Today, +0HRS" or "Tomorrow, +6HRS"
};

struct AlarmItem {
    int id = 0;
    int hour_24 = 7;
    int minute  = 0;
    std::string label = "Alarm";
    std::string repeat = "Every day";
    bool enabled = true;
    int last_triggered_day_min = -1;
};

struct LapEntry {
    int index = 1;
    double lap_seconds = 0.0;
    double total_seconds = 0.0;
};

/// Shared persistent logic store that survives UI close/reopen cycles
/// when running headless in the system tray.
struct ClockStateStore {
    std::vector<WorldCity> cities;
    std::vector<AlarmItem> alarms;
    int next_alarm_id = 10;
    std::string ringing_alarm_label;

    int    timer_set_h      = 0;
    int    timer_set_m      = 5;
    int    timer_set_s      = 0;
    double timer_total_sec  = 300.0;
    double timer_rem_sec    = 300.0;
    bool   timer_running    = false;
    bool   timer_finished   = false;
    std::chrono::steady_clock::time_point timer_last_tp{};

    int  last_tab   = 0;
    bool force_quit = false;

    [[nodiscard]] bool hasActiveAlarm() const {
        for (const auto& a : alarms) {
            if (a.enabled) return true;
        }
        return false;
    }

    [[nodiscard]] bool hasActiveBackgroundWork() const {
        return hasActiveAlarm() || timer_running;
    }

    [[nodiscard]] std::string trayStatusSummary() const;
};

class ClockEngine {
public:
    /// Catalog of available world cities for the '+' picker.
    [[nodiscard]] static const std::vector<WorldCity>& cityCatalog();

    /// Default initial set of world cities.
    [[nodiscard]] static std::vector<WorldCity> defaultCities();

    /// Compute high-precision live time snapshot for a given city.
    [[nodiscard]] static CityTimeSnapshot computeCityTime(const WorldCity& city);

    /// Format stopwatch time (e.g. "01:24.38").
    [[nodiscard]] static std::string formatStopwatch(double seconds);

    /// Format countdown timer time (e.g. "05:00" or "01:15:30").
    [[nodiscard]] static std::string formatTimer(double seconds);

    /// Format target end clock time given remaining seconds (e.g. "6:45 PM").
    [[nodiscard]] static std::string formatEndTime(double remaining_seconds);

    /// Format 24h hour/minute as 12h string + AM/PM.
    [[nodiscard]] static std::pair<std::string, std::string> formatAlarmTime(int hour_24, int minute);

    /// Fire a non-blocking desktop notification when an alarm or timer completes.
    static void sendDesktopAlert(const std::string& title, const std::string& body);

    /// Start looping alarm/timer ringtone (checks custom/system sounds, falls back to built-in chime WAV).
    static void startRingtone();

    /// Immediately stop any active alarm/timer ringtone playback.
    static void stopRingtone();
};

} // namespace vclock

