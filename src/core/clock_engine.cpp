/// @file clock_engine.cpp
/// @brief Core time, world clock, alarm, stopwatch, and timer calculations.

#include "core/clock_engine.hpp"

#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <numbers>
#include <sstream>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace vclock {

namespace {

int localUtcOffsetMinutes() {
    std::time_t now = std::time(nullptr);
    struct tm local_tm{};
    localtime_r(&now, &local_tm);
    return static_cast<int>(local_tm.tm_gmtoff / 60);
}

std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

} // namespace

const std::vector<WorldCity>& ClockEngine::cityCatalog() {
    static const std::vector<WorldCity> kCities = {
        {"Baghdad",       "Iraq",           +180},
        {"Riyadh",        "Saudi Arabia",   +180},
        {"Dubai",         "UAE",            +240},
        {"Cairo",         "Egypt",          +120},
        {"Istanbul",      "Turkey",         +180},
        {"London",        "UK",               +0},
        {"Paris",         "France",          +60},
        {"Berlin",        "Germany",         +60},
        {"Madrid",        "Spain",           +60},
        {"Rome",          "Italy",           +60},
        {"Moscow",        "Russia",         +180},
        {"New York",      "USA",            -300},
        {"Chicago",       "USA",            -360},
        {"Los Angeles",   "USA",            -480},
        {"Toronto",       "Canada",         -300},
        {"Sao Paulo",     "Brazil",         -180},
        {"Tokyo",         "Japan",          +540},
        {"Seoul",         "South Korea",    +540},
        {"Singapore",     "Singapore",      +480},
        {"Hong Kong",     "China",          +480},
        {"Beijing",       "China",          +480},
        {"Bangkok",       "Thailand",       +420},
        {"Mumbai",        "India",          +330},
        {"Karachi",       "Pakistan",       +300},
        {"Sydney",        "Australia",      +660},
        {"Auckland",      "New Zealand",    +780},
        {"Johannesburg",  "South Africa",   +120},
        {"Honolulu",      "USA",            -600},
    };
    return kCities;
}

std::vector<WorldCity> ClockEngine::defaultCities() {
    return {
        {"Baghdad",   "Iraq",        +180},
        {"Tokyo",     "Japan",       +540},
        {"Sydney",    "Australia",   +660},
        {"London",    "UK",            +0},
        {"Paris",     "France",       +60},
        {"New York",  "USA",         -300},
    };
}

CityTimeSnapshot ClockEngine::computeCityTime(const WorldCity& city) {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto secs_since_epoch = duration_cast<seconds>(now.time_since_epoch());
    const auto micros = duration_cast<microseconds>(now.time_since_epoch() - secs_since_epoch).count();
    const double sub_sec = std::clamp(static_cast<double>(micros) / 1e6, 0.0, 0.999999);

    const std::time_t utc_sec = static_cast<std::time_t>(secs_since_epoch.count());
    const int local_off_min = localUtcOffsetMinutes();

    // Local date (for Today / Tomorrow / Yesterday comparison)
    struct tm local_tm{};
    localtime_r(&utc_sec, &local_tm);

    // City time via UTC + city offset
    const std::time_t city_epoch = utc_sec + static_cast<std::time_t>(city.utc_offset_minutes) * 60;
    struct tm city_tm{};
    gmtime_r(&city_epoch, &city_tm);

    CityTimeSnapshot snap;
    snap.hour_24    = city_tm.tm_hour;
    snap.minute     = city_tm.tm_min;
    snap.second     = city_tm.tm_sec;
    snap.sub_second = sub_sec;
    snap.is_pm      = (snap.hour_24 >= 12);
    snap.hour_12    = snap.hour_24 % 12;
    if (snap.hour_12 == 0) snap.hour_12 = 12;

    if (snap.hour_24 >= 19 || snap.hour_24 < 5) {
        snap.phase = DayPhase::Night;
        snap.is_night = true;
    } else if (snap.hour_24 >= 5 && snap.hour_24 < 7) {
        snap.phase = DayPhase::Dawn;
        snap.is_night = false;
    } else if (snap.hour_24 >= 17 && snap.hour_24 < 19) {
        snap.phase = DayPhase::Dusk;
        snap.is_night = true;
    } else {
        snap.phase = DayPhase::Day;
        snap.is_night = false;
    }

    std::ostringstream ts;
    ts << snap.hour_12 << ":" << std::setw(2) << std::setfill('0') << snap.minute;
    snap.digital_time = ts.str();
    snap.am_pm = snap.is_pm ? "PM" : "AM";

    // Relative day calculation
    int local_day_key = local_tm.tm_year * 400 + local_tm.tm_yday;
    int city_day_key  = city_tm.tm_year * 400 + city_tm.tm_yday;
    std::string day_str = "Today";
    if (city_day_key > local_day_key) day_str = "Tomorrow";
    else if (city_day_key < local_day_key) day_str = "Yesterday";

    int diff_min = city.utc_offset_minutes - local_off_min;
    int diff_hr  = diff_min / 60;
    int rem_min  = std::abs(diff_min % 60);

    std::ostringstream os;
    os << day_str << ", " << (diff_min >= 0 ? "+" : "") << diff_hr;
    if (rem_min > 0) {
        os << ":" << std::setw(2) << std::setfill('0') << rem_min;
    }
    os << (std::abs(diff_hr) == 1 && rem_min == 0 ? "HR" : "HRS");
    snap.offset_label = os.str();

    return snap;
}

std::string ClockEngine::formatStopwatch(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    int total_cs = static_cast<int>(std::floor(seconds * 100.0 + 0.0001));
    int cs = total_cs % 100;
    int total_s = total_cs / 100;
    int s = total_s % 60;
    int m = (total_s / 60) % 60;
    int h = total_s / 3600;

    std::ostringstream ss;
    if (h > 0) {
        ss << std::setw(2) << std::setfill('0') << h << ":";
    }
    ss << std::setw(2) << std::setfill('0') << m << ":"
       << std::setw(2) << std::setfill('0') << s << "."
       << std::setw(2) << std::setfill('0') << cs;
    return ss.str();
}

std::string ClockEngine::formatTimer(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    int total_s = static_cast<int>(std::ceil(seconds - 0.001));
    if (total_s < 0) total_s = 0;
    int s = total_s % 60;
    int m = (total_s / 60) % 60;
    int h = total_s / 3600;

    std::ostringstream ss;
    if (h > 0) {
        ss << std::setw(2) << std::setfill('0') << h << ":"
           << std::setw(2) << std::setfill('0') << m << ":"
           << std::setw(2) << std::setfill('0') << s;
    } else {
        ss << std::setw(2) << std::setfill('0') << m << ":"
           << std::setw(2) << std::setfill('0') << s;
    }
    return ss.str();
}

std::string ClockEngine::formatEndTime(double remaining_seconds) {
    std::time_t target = std::time(nullptr) + static_cast<std::time_t>(std::ceil(remaining_seconds));
    struct tm tm_res{};
    localtime_r(&target, &tm_res);
    auto [tstr, ap] = formatAlarmTime(tm_res.tm_hour, tm_res.tm_min);
    return tstr + " " + ap;
}

std::pair<std::string, std::string> ClockEngine::formatAlarmTime(int hour_24, int minute) {
    hour_24 = ((hour_24 % 24) + 24) % 24;
    minute  = ((minute % 60) + 60) % 60;
    bool pm = (hour_24 >= 12);
    int h12 = hour_24 % 12;
    if (h12 == 0) h12 = 12;

    std::ostringstream ss;
    ss << h12 << ":" << std::setw(2) << std::setfill('0') << minute;
    return {ss.str(), pm ? "PM" : "AM"};
}

void ClockEngine::sendDesktopAlert(const std::string& title, const std::string& body) {
    std::thread([title, body]() {
        std::string cmd = "notify-send -u normal " + shellQuote(title) + " " + shellQuote(body) + " >/dev/null 2>&1";
        (void)std::system(cmd.c_str());
    }).detach();
}

namespace {

std::atomic<bool> g_ringing{false};
std::mutex        g_ring_mu;
pid_t             g_player_pid{-1};
std::thread       g_ring_thread;

std::string ensureBuiltInChimeWav() {
    const std::string path = "/tmp/vaxp-clock-chime.wav";
    if (std::filesystem::exists(path) && std::filesystem::file_size(path) > 1024) {
        return path;
    }

    // Generate a warm harmonic bell arpeggio (C5 -> E5 -> G5 -> C6) at 44100 Hz, 16-bit mono PCM
    constexpr uint32_t kRate    = 44100;
    constexpr double   kDurSec  = 1.65;
    constexpr uint32_t kSamples = static_cast<uint32_t>(kRate * kDurSec);
    constexpr double   kNotes[] = {523.25, 659.25, 783.99, 1046.50}; // C5, E5, G5, C6
    constexpr double   kOnset[] = {0.00,   0.18,   0.36,   0.56};

    std::vector<int16_t> pcm(kSamples, 0);
    for (uint32_t i = 0; i < kSamples; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(kRate);
        double mix = 0.0;
        for (int n = 0; n < 4; ++n) {
            if (t < kOnset[n]) continue;
            double nt = t - kOnset[n];
            // Soft attack (12ms) + warm bell decay
            double attack = std::min(1.0, nt / 0.012);
            double env    = attack * std::exp(-nt * 3.4);
            double f      = kNotes[n];
            double wave   = 0.70 * std::sin(2.0 * std::numbers::pi * f * nt)
                          + 0.22 * std::sin(2.0 * std::numbers::pi * (f * 2.0) * nt)
                          + 0.08 * std::sin(2.0 * std::numbers::pi * (f * 3.0) * nt);
            mix += wave * env * 0.38;
        }
        mix = std::clamp(mix, -0.95, 0.95);
        pcm[i] = static_cast<int16_t>(mix * 32767.0);
    }

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return "";

    uint32_t data_bytes = kSamples * 2;
    uint32_t riff_size  = 36 + data_bytes;
    uint16_t audio_fmt  = 1; // PCM
    uint16_t channels   = 1;
    uint32_t byte_rate  = kRate * 2;
    uint16_t block_aln  = 2;
    uint16_t bits_ps    = 16;
    uint32_t fmt_size   = 16;

    ofs.write("RIFF", 4);
    ofs.write(reinterpret_cast<const char*>(&riff_size), 4);
    ofs.write("WAVEfmt ", 8);
    ofs.write(reinterpret_cast<const char*>(&fmt_size), 4);
    ofs.write(reinterpret_cast<const char*>(&audio_fmt), 2);
    ofs.write(reinterpret_cast<const char*>(&channels), 2);
    ofs.write(reinterpret_cast<const char*>(&kRate), 4);
    ofs.write(reinterpret_cast<const char*>(&byte_rate), 4);
    ofs.write(reinterpret_cast<const char*>(&block_aln), 2);
    ofs.write(reinterpret_cast<const char*>(&bits_ps), 2);
    ofs.write("data", 4);
    ofs.write(reinterpret_cast<const char*>(&data_bytes), 4);
    ofs.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(data_bytes));
    return path;
}

std::string resolveRingtoneFile() {
    std::vector<std::string> candidates;
    if (const char* home = std::getenv("HOME")) {
        std::string h(home);
        candidates.push_back(h + "/.config/vaxp-clock/alarm.wav");
        candidates.push_back(h + "/.config/vaxp-clock/alarm.ogg");
    }
    candidates.push_back("/usr/share/clock/sounds/alarm.wav");
    candidates.push_back("/usr/share/clock/sounds/alarm.ogg");
    candidates.push_back("/usr/share/sounds/vaxp/alarm.wav");
    candidates.push_back("/usr/share/sounds/freedesktop/stereo/alarm-clock-elapsed.oga");

    for (const auto& p : candidates) {
        if (std::filesystem::exists(p)) return p;
    }
    return ensureBuiltInChimeWav();
}

std::string findAudioPlayer() {
    static constexpr const char* kPlayers[] = {
        "/usr/bin/pw-play",
        "/usr/bin/paplay",
        "/usr/bin/aplay",
    };
    for (const char* p : kPlayers) {
        if (::access(p, X_OK) == 0) return std::string(p);
    }
    return "";
}

} // namespace

void ClockEngine::startRingtone() {
    if (g_ringing.exchange(true)) return;
    if (g_ring_thread.joinable()) g_ring_thread.join();

    g_ring_thread = std::thread([]() {
        const std::string sound_file = resolveRingtoneFile();
        const std::string player     = findAudioPlayer();
        if (sound_file.empty() || player.empty()) {
            g_ringing.store(false);
            return;
        }

        while (g_ringing.load(std::memory_order_acquire)) {
            pid_t pid = ::fork();
            if (pid == 0) {
                // Child: silence stdout/stderr and exec audio player
                (void)std::freopen("/dev/null", "w", stdout);
                (void)std::freopen("/dev/null", "w", stderr);
                ::execl(player.c_str(), player.c_str(), sound_file.c_str(), static_cast<char*>(nullptr));
                ::_exit(127);
            } else if (pid > 0) {
                {
                    std::lock_guard<std::mutex> lk(g_ring_mu);
                    g_player_pid = pid;
                }
                int status = 0;
                ::waitpid(pid, &status, 0);
                {
                    std::lock_guard<std::mutex> lk(g_ring_mu);
                    g_player_pid = -1;
                }
            } else {
                break;
            }

            // Short rhythmic pause between chimes (interruptible in 50ms steps)
            for (int i = 0; i < 12 && g_ringing.load(std::memory_order_acquire); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
    });
}

void ClockEngine::stopRingtone() {
    if (!g_ringing.exchange(false)) return;
    {
        std::lock_guard<std::mutex> lk(g_ring_mu);
        if (g_player_pid > 0) {
            ::kill(g_player_pid, SIGTERM);
        }
    }
    if (g_ring_thread.joinable()) {
        g_ring_thread.join();
    }
}

std::string ClockStateStore::trayStatusSummary() const {
    if (timer_running) {
        return "Timer: " + ClockEngine::formatTimer(timer_rem_sec) + " remaining";
    }
    int active_count = 0;
    const AlarmItem* first_active = nullptr;
    for (const auto& a : alarms) {
        if (a.enabled) {
            ++active_count;
            if (!first_active) first_active = &a;
        }
    }
    if (active_count == 1 && first_active) {
        auto [t, ap] = ClockEngine::formatAlarmTime(first_active->hour_24, first_active->minute);
        return "Alarm: " + t + " " + ap + " (" + first_active->label + ")";
    }
    if (active_count > 1) {
        return std::to_string(active_count) + " active alarms";
    }
    return "Clock running in background";
}

} // namespace vclock

