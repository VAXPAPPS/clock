/// @file clock_app.cpp
/// @brief VAXP Clock — World Clock, Alarms, Stopwatch, and Timers with spring-physics animations.

#include "ui/clock_app.hpp"
#include "ui/clock_dials.hpp"
#include "core/clock_engine.hpp"
#include "core/global_menu_exporter.hpp"
#include "core/i18n.hpp"

#include "enki/animation/ticker.hpp"
#include "enki/app/app.hpp"
#include "enki/app/theme.hpp"
#include "enki/platform/platform.hpp"
#include "enki/rendering/canvas.hpp"
#include "enki/rendering/paint.hpp"
#include "enki/widgets/container.hpp"
#include "enki/widgets/detail/canvas_painter.hpp"
#include "enki/widgets/flexbox.hpp"
#include "enki/widgets/gesture_detector.hpp"
#include "enki/widgets/scroll_view.hpp"
#include "enki/widgets/stack.hpp"
#include "enki/widgets/text.hpp"
#include "enki/widgets/window_frame.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <memory>
#include <numbers>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace vclock {

using namespace enki;

namespace {

std::vector<WidgetPtr> maybeMirror(std::vector<WidgetPtr> items, bool rtl) {
    if (rtl) std::reverse(items.begin(), items.end());
    return items;
}

// ── 1. Spring-Animated Sovereign Pill Segmented Control (with velocity stretch) ──

class SovereignSegmentedControl : public StatefulWidget {
public:
    std::vector<std::string> items;
    int selected_index;
    ThemeData theme;
    float item_width;
    float height;
    std::function<void(int)> on_selected;

    SovereignSegmentedControl(std::vector<std::string> labels, int active_idx, ThemeData t,
                              float seg_w, float h, std::function<void(int)> cb)
        : StatefulWidget(Key::string("vclock_tabs")),
          items(std::move(labels)), selected_index(active_idx), theme(std::move(t)),
          item_width(seg_w), height(h), on_selected(std::move(cb)) {}

    [[nodiscard]] std::unique_ptr<State> createState() override;
    [[nodiscard]] std::string_view typeName() const override { return "SovereignSegmentedControl"; }
};

class SovereignSegmentedControlState : public State {
public:
    float plate_pos_     = 0.0f;
    float plate_vel_     = 0.0f;
    float plate_stretch_ = 0.0f;
    bool  initialized_   = false;
    size_t frame_cb_     = 0;
    std::chrono::steady_clock::time_point last_tick_{};

    void ensureTicker() {
        if (frame_cb_ != 0) return;
        last_tick_ = std::chrono::steady_clock::now();
        frame_cb_ = SchedulerBinding::instance().addFrameCallback([this]() {
            if (!mounted()) { stopTicker(); return; }
            const auto* w = static_cast<const SovereignSegmentedControl*>(widget());
            const auto now = std::chrono::steady_clock::now();
            float dt = std::chrono::duration<float>(now - last_tick_).count();
            last_tick_ = now;
            dt = std::clamp(dt, 0.001f, 0.04f);

            const float target = static_cast<float>(w->selected_index);
            const float offset = plate_pos_ - target;
            if (std::abs(offset) > 1e-4f || std::abs(plate_vel_) > 1e-3f) {
                constexpr float kGlideResponse = 0.28f;
                constexpr float kStretch       = 0.09f;
                const float omega = 2.0f * std::numbers::pi_v<float> / kGlideResponse;
                const float coeff = plate_vel_ + omega * offset;
                const float decay = std::exp(-omega * dt);
                const float next  = (offset + coeff * dt) * decay;
                plate_vel_ = (coeff - omega * (offset + coeff * dt)) * decay;

                if (std::abs(next) < 1e-3f && std::abs(plate_vel_) < 1e-2f) {
                    setState([this, target]() {
                        plate_pos_ = target;
                        plate_vel_ = 0.0f;
                        plate_stretch_ = 0.0f;
                    });
                    stopTicker();
                } else {
                    const float top_speed = omega / std::numbers::e_v<float>;
                    const float next_pos = target + next;
                    const float next_str = kStretch * std::min(1.0f, std::abs(plate_vel_) / top_speed);
                    setState([this, next_pos, next_str]() {
                        plate_pos_ = next_pos;
                        plate_stretch_ = next_str;
                    });
                }
            } else {
                plate_pos_ = target;
                plate_vel_ = 0.0f;
                plate_stretch_ = 0.0f;
                stopTicker();
            }
        });
    }

    void stopTicker() {
        if (frame_cb_ != 0) {
            SchedulerBinding::instance().removeFrameCallback(frame_cb_);
            frame_cb_ = 0;
        }
    }

    void dispose() override {
        stopTicker();
        State::dispose();
    }

    WidgetPtr build(BuildContext&) override {
        const auto* w = static_cast<const SovereignSegmentedControl*>(widget());
        if (!initialized_) {
            plate_pos_ = static_cast<float>(w->selected_index);
            initialized_ = true;
        } else if (std::abs(plate_pos_ - static_cast<float>(w->selected_index)) > 1e-4f) {
            ensureTicker();
        }

        const int count = static_cast<int>(w->items.size());
        const float pad = 2.5f;
        const float seg_w = w->item_width;
        const float h = w->height;
        const float total_w = static_cast<float>(count) * seg_w + pad * 2.0f;
        const bool dark = w->theme.is_dark;

        const bool rtl = i18n::is_rtl();
        const float pos = rtl ? (static_cast<float>(std::max(0, count - 1)) - plate_pos_) : plate_pos_;
        const float str = plate_stretch_;
        const Color track_bg  = dark ? 0x18FFFFFF : 0x0E000000;
        const Color plate_bg  = dark ? w->theme.control_plate : 0xFFFFFFFF;
        const Color plate_rim = dark ? 0x26FFFFFF : 0x16000000;

        auto bg_layer = detail::canvasPainter({
            .painter = [pad, seg_w, h, pos, str, track_bg, plate_bg, plate_rim, dark](Canvas& c, Size sz) {
                const Rect track{0.0f, 0.0f, sz.width, sz.height};
                c.drawRRect(track, BorderRadius::circular(h * 0.5f), dials::makeFill(track_bg));

                const float ph = h - pad * 2.0f;
                const float pw = seg_w * (1.0f + str);
                const float px = pad + pos * seg_w - (pw - seg_w) * 0.5f;
                const Rect plate{std::clamp(px, pad, sz.width - pad - pw), pad, pw, ph};
                const BorderRadius prad = BorderRadius::circular(ph * 0.5f);

                if (!dark) {
                    c.drawRRectShadow(plate, prad, 0x1C000000, 4.0f, Point{0.0f, 1.5f});
                }
                c.drawRRect(plate, prad, dials::makeFill(plate_bg));
                c.drawRRect(plate, prad, dials::makeStroke(plate_rim, 0.9f));
            },
            .width  = StyleValue::point(total_w),
            .height = StyleValue::point(h),
        });

        std::vector<WidgetPtr> labels;
        labels.reserve(w->items.size());
        for (int i = 0; i < count; ++i) {
            const bool active = (i == w->selected_index);
            GestureDetectorProps gp;
            gp.hit_test_behavior = HitTestBehavior::Opaque;
            gp.cursor_type = SystemCursor::Pointer;
            auto cb = w->on_selected;
            gp.on_tap = [cb, i]() { if (cb) cb(i); };
            gp.child = container({
                .align = Alignment::Center,
                .width = StyleValue::point(seg_w),
                .height = StyleValue::point(h - pad * 2.0f),
                .child = text(w->items[static_cast<size_t>(i)], {
                    .color = active ? w->theme.text : w->theme.disabled_text,
                    .font_size = 12.5f,
                    .font_weight = active ? FontWeight::SemiBold : FontWeight::Medium,
                }),
            });
            labels.push_back(std::make_shared<GestureDetector>(gp));
        }

        auto fg_row = container({
            .width = StyleValue::point(total_w),
            .height = StyleValue::point(h),
            .padding = StyleInsets::all(StyleValue::point(pad)),
            .child = row({
                .align_items = Align::Center,
                .height = 100_pct,
                .children = maybeMirror(std::move(labels), rtl),
            }),
        });

        return container({
            .width = StyleValue::point(total_w),
            .height = StyleValue::point(h),
            .child = stack({
                .children = {
                    bg_layer,
                    positioned({
                        .child = fg_row,
                        .top = 0_px,
                        .left = 0_px,
                    }),
                },
            }),
        });
    }
};

std::unique_ptr<State> SovereignSegmentedControl::createState() {
    return std::make_unique<SovereignSegmentedControlState>();
}

// ── 2. GPU-Accelerated Tab Transition RenderBox (slide + scale + alpha fade) ──

class RenderTabTransition : public RenderBox {
public:
    float progress_  = 1.0f;
    float direction_ = 1.0f;

    RenderTabTransition(float progress, float direction)
        : progress_(progress), direction_(direction) {
        FlexboxStyle st;
        st.width  = StyleValue::percent(100.0f);
        st.height = StyleValue::percent(100.0f);
        applyFlexboxStyle(anuNode(), st);
    }

    void update(float progress, float direction) {
        if (std::abs(progress_ - progress) > 1e-4f || direction_ != direction) {
            progress_  = progress;
            direction_ = direction;
            markNeedsPaint();
        }
    }

    void paint(PaintContext& ctx) override {
        const float p = std::clamp(progress_, 0.0f, 1.0f);
        const float alpha = std::clamp(p * 1.15f, 0.0f, 1.0f);
        const float dx = (1.0f - p) * 26.0f * direction_;
        const float sc = 0.975f + 0.025f * p;

        auto& c = ctx.canvas;
        const Rect bounds{ctx.offset.x, ctx.offset.y, size_.width, size_.height};
        const float cx = ctx.offset.x + size_.width * 0.5f;
        const float cy = ctx.offset.y + size_.height * 0.5f;

        c.save();
        if (alpha < 0.995f) c.saveLayerAlpha(alpha, &bounds);
        if (std::abs(dx) > 0.05f || std::abs(sc - 1.0f) > 0.0005f) {
            c.translate(cx + dx, cy);
            c.scale(sc, sc);
            c.translate(-cx, -cy);
        }
        for (auto* child : children_) {
            if (child) {
                auto child_ctx = ctx.withOffset(child->offset());
                child->paint(child_ctx);
            }
        }
        if (alpha < 0.995f) c.restore();
        c.restore();
    }
};

class TabTransitionWidget : public SingleChildRenderObjectWidget {
public:
    float progress;
    float direction;

    TabTransitionWidget(float p, float dir, WidgetPtr child)
        : SingleChildRenderObjectWidget(Key::string("tab_transition"), std::move(child)),
          progress(p), direction(dir) {}

    [[nodiscard]] std::string_view typeName() const override { return "TabTransitionWidget"; }
    [[nodiscard]] std::unique_ptr<RenderObject> createRenderObject(BuildContext&) override {
        return std::make_unique<RenderTabTransition>(progress, direction);
    }
    void updateRenderObject(BuildContext&, RenderObject& ro) override {
        static_cast<RenderTabTransition&>(ro).update(progress, direction);
    }
};

GradientConfig cardAtmosphere(DayPhase phase, bool is_dark) {
    if (!is_dark) {
        switch (phase) {
            case DayPhase::Night: return GradientConfig::linear({0xFFE6EAF5, 0xFFF7F8FC}, {0.0f, 0.0f}, {0.0f, 1.0f});
            case DayPhase::Dawn:  return GradientConfig::linear({0xFFF7EAE2, 0xFFFFFFFF}, {0.0f, 0.0f}, {0.0f, 1.0f});
            case DayPhase::Dusk:  return GradientConfig::linear({0xFFEEE8F5, 0xFFFFFFFF}, {0.0f, 0.0f}, {0.0f, 1.0f});
            case DayPhase::Day:   return GradientConfig::linear({0xFFEFF4FA, 0xFFFFFFFF}, {0.0f, 0.0f}, {0.0f, 1.0f});
        }
    }
    switch (phase) {
        case DayPhase::Night: return GradientConfig::linear({0xFF222738, 0xFF1A1B20}, {0.0f, 0.0f}, {0.0f, 1.0f});
        case DayPhase::Dawn:  return GradientConfig::linear({0xFF3E302C, 0xFF1C1C20}, {0.0f, 0.0f}, {0.0f, 1.0f});
        case DayPhase::Dusk:  return GradientConfig::linear({0xFF32283A, 0xFF1B1B20}, {0.0f, 0.0f}, {0.0f, 1.0f});
        case DayPhase::Day:   return GradientConfig::linear({0xFF282E3A, 0xFF1B1C20}, {0.0f, 0.0f}, {0.0f, 1.0f});
    }
    return GradientConfig::linear({0xFF24262E, 0xFF1B1C20}, {0.0f, 0.0f}, {0.0f, 1.0f});
}

} // namespace

class ClockAppState : public State {
public:
    // Navigation & animation state
    int   current_tab_    = 0; // 0: World Clock, 1: Alarms, 2: Stopwatch, 3: Timers
    float tab_anim_       = 1.0f;
    float tab_anim_vel_   = 0.0f;
    float tab_anim_dir_   = 1.0f;
    bool  edit_mode_      = false;
    float edit_anim_      = 0.0f;
    bool  add_sheet_open_ = false;
    int   win_w_          = 920;

    // Continuous animation clock
    std::chrono::steady_clock::time_point start_time_{};
    std::chrono::steady_clock::time_point last_frame_{};
    double anim_time_ = 0.0;

    // Tab 0: World Clock
    std::vector<WorldCity> cities_;

    // Tab 1: Alarms
    std::vector<AlarmItem> alarms_;
    int next_alarm_id_ = 10;
    std::unordered_map<int, float> switch_pos_;
    std::string alarm_h_str_ = "07";
    std::string alarm_m_str_ = "30";
    bool        alarm_is_pm_ = false;
    std::string alarm_label_str_ = "Alarm";
    bool        alarm_days_[7] = {true, true, true, true, true, true, true}; // Sun..Sat
    std::string ringing_alarm_label_;

    // Tab 2: Stopwatch
    bool sw_running_ = false;
    double sw_accumulated_ = 0.0;
    double sw_lap_start_   = 0.0;
    std::chrono::steady_clock::time_point sw_start_tp_{};
    std::vector<LapEntry> sw_laps_;

    // Tab 3: Timers
    int timer_set_h_ = 0;
    int timer_set_m_ = 5;
    int timer_set_s_ = 0;
    bool timer_custom_open_ = false;
    std::string custom_h_str_ = "00";
    std::string custom_m_str_ = "05";
    std::string custom_s_str_ = "00";
    double timer_total_sec_ = 300.0;
    double timer_rem_sec_   = 300.0;
    bool timer_running_     = false;
    bool timer_finished_    = false;
    std::chrono::steady_clock::time_point timer_last_tp_{};

    // Active direct-typing focus field:
    // 0: None, 1: AlarmH, 2: AlarmM, 3: AlarmLabel, 4: TimerH, 5: TimerM, 6: TimerS
    int focused_field_ = 0;

    GlobalMenuExporter global_menu_;
    std::shared_ptr<ClockStateStore> store_;
    SlotId resize_slot_ = 0;
    SlotId key_slot_    = 0;
    SlotId text_slot_   = 0;
    size_t frame_cb_    = 0;

    double currentStopwatchSec() const {
        if (!sw_running_) return sw_accumulated_;
        double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - sw_start_tp_).count();
        return sw_accumulated_ + std::max(0.0, dt);
    }

    void switchTab(int idx) {
        idx = std::clamp(idx, 0, 3);
        if (idx == current_tab_) return;
        float dir = (idx > current_tab_) ? 1.0f : -1.0f;
        setState([this, idx, dir]() {
            current_tab_       = idx;
            tab_anim_          = 0.0f;
            tab_anim_vel_      = 0.0f;
            tab_anim_dir_      = dir;
            add_sheet_open_    = false;
            timer_custom_open_ = false;
            focused_field_     = 0;
            if (idx >= 2) edit_mode_ = false;
        });
    }

    GlobalMenuState buildMenuState() const {
        int tmode = 0;
        switch (ThemeManager::mode()) {
            case ThemeMode::System: tmode = 0; break;
            case ThemeMode::Light:  tmode = 1; break;
            case ThemeMode::Dark:   tmode = 2; break;
            case ThemeMode::Live:   tmode = 3; break;
        }
        return GlobalMenuState{
            .current_tab = current_tab_,
            .edit_mode   = edit_mode_,
            .theme_mode  = tmode,
        };
    }

    void syncToStore() const {
        if (!store_) return;
        store_->cities              = cities_;
        store_->alarms              = alarms_;
        store_->next_alarm_id       = next_alarm_id_;
        store_->ringing_alarm_label = ringing_alarm_label_;
        store_->timer_set_h         = timer_set_h_;
        store_->timer_set_m         = timer_set_m_;
        store_->timer_set_s         = timer_set_s_;
        store_->timer_total_sec     = timer_total_sec_;
        store_->timer_rem_sec       = timer_rem_sec_;
        store_->timer_running       = timer_running_;
        store_->timer_finished      = timer_finished_;
        store_->timer_last_tp       = timer_last_tp_;
        store_->last_tab            = current_tab_;
    }

    void handleMenuAction(GlobalMenuAction act) {
        using A = GlobalMenuAction;
        switch (act) {
            case A::AddItem:
                if (current_tab_ <= 1) setState([this]() { add_sheet_open_ = !add_sheet_open_; });
                break;
            case A::ToggleEdit:
                if (current_tab_ <= 1) setState([this]() { edit_mode_ = !edit_mode_; });
                break;
            case A::QuitApp:
                if (store_) store_->force_quit = true;
                syncToStore();
                if (App::instance()) App::instance()->quit();
                break;
            case A::TabWorldClock: switchTab(0); break;
            case A::TabAlarms:     switchTab(1); break;
            case A::TabStopwatch:  switchTab(2); break;
            case A::TabTimers:     switchTab(3); break;
            case A::ThemeSystem:   ThemeManager::setMode(ThemeMode::System); break;
            case A::ThemeLight:    ThemeManager::setMode(ThemeMode::Light);  break;
            case A::ThemeDark:     ThemeManager::setMode(ThemeMode::Dark);   break;
            case A::ThemeLive:     ThemeManager::setMode(ThemeMode::Live);   break;
            case A::None:          break;
        }
        global_menu_.sync_state(buildMenuState());
    }

    void initState() override {
        State::initState();
        start_time_ = std::chrono::steady_clock::now();
        last_frame_ = start_time_;

        const auto* w = static_cast<const ClockApp*>(widget());
        store_ = w ? w->store : nullptr;
        if (store_) {
            cities_              = store_->cities.empty() ? ClockEngine::defaultCities() : store_->cities;
            alarms_              = store_->alarms;
            next_alarm_id_       = store_->next_alarm_id;
            ringing_alarm_label_ = store_->ringing_alarm_label;
            timer_set_h_         = store_->timer_set_h;
            timer_set_m_         = store_->timer_set_m;
            timer_set_s_         = store_->timer_set_s;
            timer_total_sec_     = store_->timer_total_sec;
            timer_rem_sec_       = store_->timer_rem_sec;
            timer_running_       = store_->timer_running;
            timer_finished_      = store_->timer_finished;
            timer_last_tp_       = store_->timer_running ? std::chrono::steady_clock::now() : store_->timer_last_tp;
            current_tab_         = std::clamp(store_->last_tab, 0, 3);
        } else {
            cities_ = ClockEngine::defaultCities();
            alarms_ = {
                {1, 6, 30, "Wake Up",  "Weekdays",  false, -1},
                {2, 8,  0, "Standup",  "Mon–Fri",   false, -1},
                {3, 22, 0, "Wind Down","Every day", false, -1},
            };
        }
        for (const auto& a : alarms_) {
            switch_pos_[a.id] = a.enabled ? 1.0f : 0.0f;
        }

        if (App::instance()) {
            auto& win = App::instance()->window();
            Size sz = win.getSize();
            if (sz.width > 0.0f) win_w_ = static_cast<int>(sz.width);
            resize_slot_ = win.onResize().connect([this](int w, int) {
                if (!mounted()) return;
                if (w > 0 && w != win_w_) setState([this, w]() { win_w_ = w; });
            });
        }

        if (Platform::instance()) {
            text_slot_ = Platform::instance()->onTextInput().connect([this](std::string_view txt) {
                if (!mounted() || focused_field_ == 0 || txt.empty()) return;
                if (focused_field_ == 3) {
                    // Alarm label (free text)
                    for (char c : txt) {
                        if (static_cast<unsigned char>(c) >= 0x20 && alarm_label_str_.size() < 28) {
                            setState([this, c]() { alarm_label_str_.push_back(c); });
                        }
                    }
                    return;
                }
                // Numeric 2-digit fields (AlarmH, AlarmM, TimerH, TimerM, TimerS)
                auto appendDigit = [&](std::string& s, int max_val) {
                    for (char c : txt) {
                        if (c < '0' || c > '9') continue;
                        std::string next = (s.size() >= 2) ? std::string(1, c) : (s + c);
                        int v = std::stoi(next);
                        if (v > max_val) next = std::string(1, c);
                        s = next;
                    }
                };
                setState([this, &appendDigit]() {
                    if (focused_field_ == 1)      appendDigit(alarm_h_str_, 12);
                    else if (focused_field_ == 2) appendDigit(alarm_m_str_, 59);
                    else if (focused_field_ == 4) appendDigit(custom_h_str_, 99);
                    else if (focused_field_ == 5) appendDigit(custom_m_str_, 59);
                    else if (focused_field_ == 6) appendDigit(custom_s_str_, 59);
                });
            });

            key_slot_ = Platform::instance()->onKeyDown().connect([this](int key, int mods) {
                if (!mounted()) return;
                bool ctrl = (mods & 2) != 0 || (mods & 4) != 0;
                if (key == 0xff1b) { // Escape
                    if (add_sheet_open_ || timer_custom_open_ || focused_field_ != 0) {
                        setState([this]() {
                            add_sheet_open_    = false;
                            timer_custom_open_ = false;
                            focused_field_     = 0;
                        });
                    }
                    return;
                }
                if (focused_field_ != 0 && !ctrl) {
                    if (key == 0xff08 || key == 0x08) { // Backspace
                        setState([this]() {
                            auto pop = [](std::string& s) { if (!s.empty()) s.pop_back(); };
                            if (focused_field_ == 1)      pop(alarm_h_str_);
                            else if (focused_field_ == 2) pop(alarm_m_str_);
                            else if (focused_field_ == 3) pop(alarm_label_str_);
                            else if (focused_field_ == 4) pop(custom_h_str_);
                            else if (focused_field_ == 5) pop(custom_m_str_);
                            else if (focused_field_ == 6) pop(custom_s_str_);
                        });
                        return;
                    }
                    if (key == 0xff09) { // Tab cycles focus within active sheet
                        setState([this]() {
                            if (focused_field_ >= 1 && focused_field_ <= 3) {
                                focused_field_ = (focused_field_ % 3) + 1;
                            } else if (focused_field_ >= 4 && focused_field_ <= 6) {
                                focused_field_ = 4 + ((focused_field_ - 4 + 1) % 3);
                            }
                        });
                        return;
                    }
                    if (key == 0xff0d || key == 0xff8d) { // Enter commits
                        if (focused_field_ >= 1 && focused_field_ <= 3) saveNewAlarm();
                        else if (focused_field_ >= 4 && focused_field_ <= 6) applyCustomTimer();
                        return;
                    }
                    return;
                }
                if (key == ' ' && !ctrl) {
                    if (current_tab_ == 2) toggleStopwatch();
                    else if (current_tab_ == 3) toggleTimer();
                    return;
                }
                if (!ctrl) return;
                char ch = static_cast<char>(std::tolower(static_cast<unsigned char>(key & 0xFF)));
                if (ch == '1') switchTab(0);
                else if (ch == '2') switchTab(1);
                else if (ch == '3') switchTab(2);
                else if (ch == '4') switchTab(3);
                else if (ch == 'n') handleMenuAction(GlobalMenuAction::AddItem);
                else if (ch == 'e') handleMenuAction(GlobalMenuAction::ToggleEdit);
                else if (ch == 'q') handleMenuAction(GlobalMenuAction::QuitApp);
            });
        }

        global_menu_.start(buildMenuState());

        // Master 60fps animation & live-clock heartbeat
        frame_cb_ = SchedulerBinding::instance().addFrameCallback([this]() {
            if (!mounted()) return;

            for (auto act : global_menu_.take_pending_actions()) {
                handleMenuAction(act);
            }

            const auto now = std::chrono::steady_clock::now();
            float dt = std::chrono::duration<float>(now - last_frame_).count();
            last_frame_ = now;
            dt = std::clamp(dt, 0.001f, 0.05f);
            anim_time_ = std::chrono::duration<double>(now - start_time_).count();

            bool needs_redraw = false;

            // 1. Tab transition spring
            if (tab_anim_ < 0.999f || std::abs(tab_anim_vel_) > 0.005f) {
                constexpr float kStiff = 320.0f;
                constexpr float kDamp  = 27.0f;
                float accel = -kStiff * (tab_anim_ - 1.0f) - kDamp * tab_anim_vel_;
                tab_anim_vel_ += accel * dt;
                tab_anim_     += tab_anim_vel_ * dt;
                if (std::abs(tab_anim_ - 1.0f) < 0.0015f && std::abs(tab_anim_vel_) < 0.01f) {
                    tab_anim_ = 1.0f;
                    tab_anim_vel_ = 0.0f;
                }
                needs_redraw = true;
            }

            // 2. Edit badge spring
            float edit_target = edit_mode_ ? 1.0f : 0.0f;
            if (std::abs(edit_anim_ - edit_target) > 0.002f) {
                edit_anim_ += (edit_target - edit_anim_) * std::min(1.0f, dt * 14.0f);
                if (std::abs(edit_anim_ - edit_target) <= 0.002f) edit_anim_ = edit_target;
                needs_redraw = true;
            }

            // 3. Alarm switch springs
            for (const auto& a : alarms_) {
                float& sp = switch_pos_[a.id];
                float target = a.enabled ? 1.0f : 0.0f;
                if (std::abs(sp - target) > 0.002f) {
                    sp += (target - sp) * std::min(1.0f, dt * 16.0f);
                    if (std::abs(sp - target) <= 0.002f) sp = target;
                    needs_redraw = true;
                }
            }

            // 4. Live Alarm minute checker
            {
                std::time_t tnow = std::time(nullptr);
                struct tm ltm{};
                localtime_r(&tnow, &ltm);
                int day_min = ltm.tm_yday * 1440 + ltm.tm_hour * 60 + ltm.tm_min;
                for (auto& a : alarms_) {
                    if (a.enabled && a.hour_24 == ltm.tm_hour && a.minute == ltm.tm_min &&
                        a.last_triggered_day_min != day_min) {
                        a.last_triggered_day_min = day_min;
                        ringing_alarm_label_ = a.label;
                        ClockEngine::sendDesktopAlert("VAXP Clock — Alarm", a.label);
                        ClockEngine::startRingtone();
                        needs_redraw = true;
                    }
                }
            }

            // 5. Timer countdown tick
            if (timer_running_) {
                double tdt = std::chrono::duration<double>(now - timer_last_tp_).count();
                timer_last_tp_ = now;
                timer_rem_sec_ = std::max(0.0, timer_rem_sec_ - std::max(0.0, tdt));
                if (timer_rem_sec_ <= 0.001) {
                    timer_rem_sec_  = 0.0;
                    timer_running_  = false;
                    timer_finished_ = true;
                    ClockEngine::sendDesktopAlert("VAXP Clock — Timer Done", "Your countdown timer has finished.");
                    ClockEngine::startRingtone();
                }
                needs_redraw = true;
            }

            // Continuous 60fps sweep for World Clock dials, Stopwatch when running, or pulsing finished timer
            if (current_tab_ == 0 || (current_tab_ == 2 && sw_running_) ||
                (current_tab_ == 3 && (timer_running_ || timer_finished_)) || !ringing_alarm_label_.empty()) {
                needs_redraw = true;
            }

            if (needs_redraw) {
                setState([] {});
            }
        });
    }

    void dispose() override {
        syncToStore();
        global_menu_.stop();
        if (frame_cb_ != 0) {
            SchedulerBinding::instance().removeFrameCallback(frame_cb_);
            frame_cb_ = 0;
        }
        if (resize_slot_ != 0 && App::instance()) {
            App::instance()->window().onResize().disconnect(resize_slot_);
            resize_slot_ = 0;
        }
        if (Platform::instance()) {
            if (text_slot_ != 0) {
                Platform::instance()->onTextInput().disconnect(text_slot_);
                text_slot_ = 0;
            }
            if (key_slot_ != 0) {
                Platform::instance()->onKeyDown().disconnect(key_slot_);
                key_slot_ = 0;
            }
        }
        State::dispose();
    }

    // ── Actions ──
    void toggleStopwatch() {
        setState([this]() {
            if (sw_running_) {
                sw_accumulated_ = currentStopwatchSec();
                sw_running_ = false;
            } else {
                sw_start_tp_ = std::chrono::steady_clock::now();
                sw_running_ = true;
            }
        });
    }

    void lapOrResetStopwatch() {
        setState([this]() {
            if (sw_running_) {
                double tot = currentStopwatchSec();
                double lap = tot - sw_lap_start_;
                sw_lap_start_ = tot;
                sw_laps_.insert(sw_laps_.begin(), LapEntry{static_cast<int>(sw_laps_.size()) + 1, lap, tot});
            } else {
                sw_accumulated_ = 0.0;
                sw_lap_start_   = 0.0;
                sw_laps_.clear();
            }
        });
    }

    static int safeParseInt(const std::string& s, int fallback, int lo, int hi) {
        if (s.empty()) return fallback;
        try { return std::clamp(std::stoi(s), lo, hi); } catch (...) { return fallback; }
    }

    static std::string pad2(int v) {
        std::ostringstream ss;
        ss << std::setw(2) << std::setfill('0') << std::max(0, v);
        return ss.str();
    }

    void saveNewAlarm() {
        int h12 = safeParseInt(alarm_h_str_, 7, 1, 12);
        int min = safeParseInt(alarm_m_str_, 0, 0, 59);
        int h24 = (h12 % 12) + (alarm_is_pm_ ? 12 : 0);

        static constexpr const char* kDayShort[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
        int count = 0;
        bool weekdays = true;
        std::string rep;
        for (int i = 0; i < 7; ++i) {
            if (alarm_days_[i]) {
                ++count;
                if (!rep.empty()) rep += " ";
                rep += kDayShort[i];
            }
            if ((i >= 1 && i <= 5) && !alarm_days_[i]) weekdays = false;
            if ((i == 0 || i == 6) && alarm_days_[i])  weekdays = false;
        }
        if (count == 7) rep = "Every day";
        else if (count == 0) rep = "Once";
        else if (weekdays) rep = "Weekdays";

        std::string lbl = alarm_label_str_.empty() ? "Alarm" : alarm_label_str_;
        setState([this, h24, min, lbl = std::move(lbl), rep = std::move(rep)]() mutable {
            int id = next_alarm_id_++;
            alarms_.push_back(AlarmItem{id, h24, min, std::move(lbl), std::move(rep), true, -1});
            switch_pos_[id] = 1.0f;
            add_sheet_open_ = false;
            focused_field_  = 0;
        });
    }

    void applyCustomTimer() {
        int h = safeParseInt(custom_h_str_, 0, 0, 99);
        int m = safeParseInt(custom_m_str_, 0, 0, 59);
        int s = safeParseInt(custom_s_str_, 0, 0, 59);
        int total = std::max(1, h * 3600 + m * 60 + s);
        setState([this, h, m, s, total]() {
            timer_running_     = false;
            timer_finished_    = false;
            timer_set_h_       = h;
            timer_set_m_       = m;
            timer_set_s_       = s;
            timer_total_sec_   = static_cast<double>(total);
            timer_rem_sec_     = timer_total_sec_;
            timer_custom_open_ = false;
            focused_field_     = 0;
        });
    }

    void setTimerPreset(int total_seconds) {
        setState([this, total_seconds]() {
            timer_running_     = false;
            timer_finished_    = false;
            timer_custom_open_ = false;
            focused_field_     = 0;
            timer_set_h_       = total_seconds / 3600;
            timer_set_m_       = (total_seconds % 3600) / 60;
            timer_set_s_       = total_seconds % 60;
            timer_total_sec_   = static_cast<double>(total_seconds);
            timer_rem_sec_     = timer_total_sec_;
        });
    }

    void toggleTimer() {
        setState([this]() {
            if (timer_finished_) {
                timer_finished_ = false;
                timer_rem_sec_  = timer_total_sec_;
                ClockEngine::stopRingtone();
                return;
            }
            if (timer_running_) {
                timer_running_ = false;
            } else {
                if (timer_rem_sec_ <= 0.0) {
                    timer_total_sec_ = std::max(1.0, static_cast<double>(timer_set_h_ * 3600 + timer_set_m_ * 60 + timer_set_s_));
                    timer_rem_sec_   = timer_total_sec_;
                }
                timer_last_tp_ = std::chrono::steady_clock::now();
                timer_running_ = true;
            }
        });
    }

    void resetTimer() {
        ClockEngine::stopRingtone();
        setState([this]() {
            timer_running_   = false;
            timer_finished_  = false;
            timer_total_sec_ = std::max(1.0, static_cast<double>(timer_set_h_ * 3600 + timer_set_m_ * 60 + timer_set_s_));
            timer_rem_sec_   = timer_total_sec_;
        });
    }

    // ── Header Leading Controls (far left): [ + ] [ Edit ] ──
    WidgetPtr buildHeaderLeading(const ThemeData& theme) {
        if (current_tab_ >= 2) {
            return container({.width = 86_px, .height = 100_pct});
        }
        const bool dark = theme.is_dark;

        GestureDetectorProps add_gp;
        add_gp.hit_test_behavior = HitTestBehavior::Opaque;
        add_gp.cursor_type = SystemCursor::Pointer;
        add_gp.on_tap = [this]() {
            setState([this]() {
                add_sheet_open_ = !add_sheet_open_;
                focused_field_  = (add_sheet_open_ && current_tab_ == 1) ? 1 : 0;
            });
        };
        add_gp.child = container({
            .color = add_sheet_open_ ? theme.accent : (dark ? 0x1AFFFFFF : 0xFFFFFFFF),
            .border_radius = BorderRadius::circular(13.0f),
            .border = Border(add_sheet_open_ ? theme.accent : (dark ? 0x26FFFFFF : 0x1C000000), 1.0f),
            .align = Alignment::Center,
            .width = 26_px,
            .height = 26_px,
            .child = dials::plusGlyph(add_sheet_open_ ? 0xFFFFFFFF : theme.text, 12.0f),
        });

        GestureDetectorProps edit_gp;
        edit_gp.hit_test_behavior = HitTestBehavior::Opaque;
        edit_gp.cursor_type = SystemCursor::Pointer;
        edit_gp.on_tap = [this]() { setState([this]() { edit_mode_ = !edit_mode_; }); };
        edit_gp.child = container({
            .color = edit_mode_ ? theme.accent : (dark ? 0x1AFFFFFF : 0xFFFFFFFF),
            .border_radius = BorderRadius::circular(13.0f),
            .border = Border(edit_mode_ ? theme.accent : (dark ? 0x26FFFFFF : 0x1C000000), 1.0f),
            .align = Alignment::Center,
            .height = 26_px,
            .padding = StyleInsets::symmetric(0_px, 12_px),
            .child = text(edit_mode_ ? i18n::tr("Done") : i18n::tr("Edit"), {
                .color = edit_mode_ ? 0xFFFFFFFF : theme.text,
                .font_size = 12.0f,
                .font_weight = FontWeight::Medium,
            }),
        });

        return row({
            .align_items = Align::Center,
            .gap = 6.0f,
            .width = 86_px,
            .height = 100_pct,
            .children = maybeMirror({
                std::make_shared<GestureDetector>(add_gp),
                std::make_shared<GestureDetector>(edit_gp),
            }, i18n::is_rtl()),
        });
    }

    // ── Tab 0: World Clock Grid (matches screenshot layout & atmosphere) ──
    WidgetPtr buildWorldClockTab(const ThemeData& theme) {
        const bool dark = theme.is_dark;
        std::vector<WidgetPtr> outer_children;

        // Optional City Picker Sheet when '+' is active
        if (add_sheet_open_) {
            std::vector<WidgetPtr> city_pills;
            for (const auto& c : ClockEngine::cityCatalog()) {
                bool exists = false;
                for (const auto& cur : cities_) {
                    if (cur.name == c.name) { exists = true; break; }
                }
                if (exists) continue;
                WorldCity copy = c;
                GestureDetectorProps gp;
                gp.hit_test_behavior = HitTestBehavior::Opaque;
                gp.cursor_type = SystemCursor::Pointer;
                gp.on_tap = [this, copy]() {
                    setState([this, copy]() {
                        cities_.push_back(copy);
                        add_sheet_open_ = false;
                    });
                };
                gp.child = container({
                    .color = dark ? 0x18FFFFFF : 0x0E000000,
                    .border_radius = BorderRadius::circular(9.0f),
                    .padding = StyleInsets::symmetric(6_px, 12_px),
                    .child = text(c.name + " (" + c.region + ")", {
                        .color = theme.text,
                        .font_size = 12.0f,
                        .font_weight = FontWeight::Medium,
                    }),
                });
                city_pills.push_back(std::make_shared<GestureDetector>(gp));
            }

            outer_children.push_back(container({
                .color = dark ? theme.second_background : 0xFFFFFFFF,
                .border_radius = BorderRadius::circular(16.0f),
                .border = Border(theme_colors::withAlpha(theme.accent, 0.45f), 1.0f),
                .width = 100_pct,
                .padding = StyleInsets::all(16_px),
                .margin = StyleInsets::only(0_px, 0_px, 16_px, 0_px),
                .child = column({
                    .gap = 10.0f,
                    .width = 100_pct,
                    .children = {
                        text(i18n::tr("Add City to World Clock"), {
                            .color = theme.text, .font_size = 14.0f, .font_weight = FontWeight::Bold,
                        }),
                        wrap({
                            .gap = 8.0f,
                            .children = std::move(city_pills),
                        }),
                    },
                }),
            }));
        }

        // Responsive 4-column card grid (shrinks to 3 or 2 columns on narrow windows)
        const int cols = (win_w_ >= 840) ? 4 : ((win_w_ >= 620) ? 3 : 2);
        const float card_gap = 14.0f;
        const float grid_w = std::max(360.0f, static_cast<float>(win_w_) - 44.0f);
        const float card_w = std::floor((grid_w - card_gap * static_cast<float>(cols - 1)) / static_cast<float>(cols));

        std::vector<WidgetPtr> rows_list;
        for (size_t start = 0; start < cities_.size(); start += static_cast<size_t>(cols)) {
            std::vector<WidgetPtr> row_cards;
            for (int c = 0; c < cols; ++c) {
                size_t idx = start + static_cast<size_t>(c);
                if (idx >= cities_.size()) break;

                const auto& city = cities_[idx];
                CityTimeSnapshot snap = ClockEngine::computeCityTime(city);

                auto card_body = column({
                    .align_items = Align::Center,
                    .gap = 6.0f,
                    .width = 100_pct,
                    .children = {
                        dials::worldClockDial(snap, anim_time_, static_cast<uint32_t>(idx + 17), 130.0f),
                        container({
                            .margin = StyleInsets::only(6_px, 0_px, 0_px, 0_px),
                            .child = text(city.name, {
                                .color = theme.text,
                                .font_size = 15.0f,
                                .font_weight = FontWeight::SemiBold,
                            }),
                        }),
                        text(snap.offset_label, {
                            .color = theme.disabled_text,
                            .font_size = 12.0f,
                            .font_weight = FontWeight::Normal,
                        }),
                        row({
                            .align_items = Align::Baseline,
                            .gap = 4.0f,
                            .children = {
                                text(snap.digital_time, {
                                    .color = theme.text,
                                    .font_size = 28.0f,
                                    .font_weight = FontWeight::Light,
                                }),
                                text(snap.am_pm, {
                                    .color = theme.disabled_text,
                                    .font_size = 13.5f,
                                    .font_weight = FontWeight::Medium,
                                }),
                            },
                        }),
                    },
                });

                std::vector<WidgetPtr> card_layers = {card_body};

                // Spring-animated red delete badge when in Edit Mode
                if (edit_anim_ > 0.02f) {
                    GestureDetectorProps del_gp;
                    del_gp.hit_test_behavior = HitTestBehavior::Opaque;
                    del_gp.cursor_type = SystemCursor::Pointer;
                    del_gp.on_tap = [this, idx]() {
                        if (idx < cities_.size()) {
                            setState([this, idx]() { cities_.erase(cities_.begin() + static_cast<std::ptrdiff_t>(idx)); });
                        }
                    };
                    float badge_sz = 22.0f * std::clamp(edit_anim_, 0.1f, 1.0f);
                    del_gp.child = container({
                        .color = 0xFFFF453A,
                        .border_radius = BorderRadius::circular(badge_sz * 0.5f),
                        .align = Alignment::Center,
                        .width = StyleValue::point(badge_sz),
                        .height = StyleValue::point(badge_sz),
                        .child = dials::minusGlyph(0xFFFFFFFF, badge_sz * 0.45f),
                    });
                    card_layers.push_back(positioned({
                        .child = std::make_shared<GestureDetector>(del_gp),
                        .top = 10_px,
                        .right = 10_px,
                    }));
                }

                row_cards.push_back(container({
                    .gradient = cardAtmosphere(snap.phase, dark),
                    .border_radius = BorderRadius::circular(18.0f),
                    .border = Border(dark ? 0x1AFFFFFF : 0x14000000, 1.0f),
                    .clip_content = true,
                    .width = StyleValue::point(card_w),
                    .padding = StyleInsets::symmetric(16_px, 12_px),
                    .child = stack({.children = std::move(card_layers)}),
                }));
            }

            rows_list.push_back(row({
                .align_items = Align::Start,
                .gap = card_gap,
                .width = 100_pct,
                .children = maybeMirror(std::move(row_cards), i18n::is_rtl()),
            }));
        }

        outer_children.push_back(column({
            .gap = card_gap,
            .width = 100_pct,
            .children = std::move(rows_list),
        }));

        return column({
            .width = 100_pct,
            .children = std::move(outer_children),
        });
    }

    // ── Tab 1: Alarms ──
    WidgetPtr buildAlarmsTab(const ThemeData& theme) {
        const bool dark = theme.is_dark;
        std::vector<WidgetPtr> items;

        if (!ringing_alarm_label_.empty()) {
            GestureDetectorProps stop_gp;
            stop_gp.hit_test_behavior = HitTestBehavior::Opaque;
            stop_gp.cursor_type = SystemCursor::Pointer;
            stop_gp.on_tap = [this]() {
                ClockEngine::stopRingtone();
                setState([this]() { ringing_alarm_label_.clear(); });
            };
            stop_gp.child = container({
                .color = 0xFFFF453A,
                .border_radius = BorderRadius::circular(9.0f),
                .padding = StyleInsets::symmetric(6_px, 14_px),
                .child = text(i18n::tr("Stop Alarm"), {.color = 0xFFFFFFFF, .font_size = 12.5f, .font_weight = FontWeight::SemiBold}),
            });

            items.push_back(container({
                .color = theme_colors::withAlpha(0xFFFF9500, dark ? 0.22f : 0.14f),
                .border_radius = BorderRadius::circular(14.0f),
                .border = Border(0xFFFF9500, 1.0f),
                .width = 100_pct,
                .padding = StyleInsets::symmetric(12_px, 16_px),
                .margin = StyleInsets::only(0_px, 0_px, 14_px, 0_px),
                .child = row({
                    .justify_content = Justify::SpaceBetween,
                    .align_items = Align::Center,
                    .width = 100_pct,
                    .children = maybeMirror({
                        text(i18n::tr("Alarm Ringing — ") + ringing_alarm_label_, {
                            .color = theme.text, .font_size = 14.5f, .font_weight = FontWeight::Bold,
                        }),
                        std::make_shared<GestureDetector>(stop_gp),
                    }, i18n::is_rtl()),
                }),
            }));
        }

        if (add_sheet_open_) {
            // Creative interactive time drum + direct keyboard typing + mouse-wheel scroll + day selector
            auto makeTimeDrum = [&](std::string& str_ref, const std::string& caption, int field_id, int min_v, int max_v) {
                const bool focused = (focused_field_ == field_id);
                auto bump = [this, &str_ref, min_v, max_v](int delta) {
                    setState([&str_ref, min_v, max_v, delta]() {
                        int span = max_v - min_v + 1;
                        int cur  = safeParseInt(str_ref, min_v, min_v, max_v);
                        int next = min_v + (((cur - min_v + delta) % span) + span) % span;
                        str_ref  = pad2(next);
                    });
                };

                auto makeMiniArrow = [&](std::string sym, int d) {
                    GestureDetectorProps gp;
                    gp.hit_test_behavior = HitTestBehavior::Opaque;
                    gp.cursor_type = SystemCursor::Pointer;
                    gp.on_tap = [bump, d]() { bump(d); };
                    gp.child = container({
                        .align = Alignment::Center,
                        .width = 58_px,
                        .height = 18_px,
                        .child = text(std::move(sym), {.color = theme.disabled_text, .font_size = 10.0f}),
                    });
                    return std::make_shared<GestureDetector>(gp);
                };

                GestureDetectorProps drum_gp;
                drum_gp.hit_test_behavior = HitTestBehavior::Opaque;
                drum_gp.cursor_type = SystemCursor::Text;
                drum_gp.on_tap = [this, field_id]() {
                    setState([this, field_id]() { focused_field_ = field_id; });
                };
                drum_gp.on_scroll = [bump](float, float dy) {
                    bump(dy > 0.0f ? 1 : -1);
                };
                drum_gp.child = container({
                    .color = dark ? 0xFF1A1C22 : 0xFFF3F4F8,
                    .border_radius = BorderRadius::circular(12.0f),
                    .border = Border(focused ? 0xFFFF9500 : (dark ? 0x24FFFFFF : 0x1A000000), focused ? 1.5f : 1.0f),
                    .align = Alignment::Center,
                    .width = 64_px,
                    .height = 48_px,
                    .child = text(str_ref.empty() ? "--" : (str_ref + (focused ? "|" : "")), {
                        .color = theme.text,
                        .font_size = 26.0f,
                        .font_weight = FontWeight::SemiBold,
                    }),
                });

                return column({
                    .align_items = Align::Center,
                    .gap = 2.0f,
                    .children = {
                        makeMiniArrow("▲", 1),
                        std::make_shared<GestureDetector>(drum_gp),
                        makeMiniArrow("▼", -1),
                        text(caption, {.color = theme.disabled_text, .font_size = 10.5f}),
                    },
                });
            };

            // AM / PM vertical toggle pill
            auto makeAmPm = [&](std::string lbl, bool pm_val) {
                bool active = (alarm_is_pm_ == pm_val);
                GestureDetectorProps gp;
                gp.hit_test_behavior = HitTestBehavior::Opaque;
                gp.cursor_type = SystemCursor::Pointer;
                gp.on_tap = [this, pm_val]() { setState([this, pm_val]() { alarm_is_pm_ = pm_val; }); };
                gp.child = container({
                    .color = active ? 0xFFFF9500 : (dark ? 0x18FFFFFF : 0x0F000000),
                    .border_radius = BorderRadius::circular(8.0f),
                    .align = Alignment::Center,
                    .width = 44_px,
                    .height = 24_px,
                    .child = text(std::move(lbl), {
                        .color = active ? 0xFFFFFFFF : theme.text,
                        .font_size = 11.5f,
                        .font_weight = FontWeight::SemiBold,
                    }),
                });
                return std::make_shared<GestureDetector>(gp);
            };

            // Label input box
            GestureDetectorProps lbl_gp;
            lbl_gp.hit_test_behavior = HitTestBehavior::Opaque;
            lbl_gp.cursor_type = SystemCursor::Text;
            lbl_gp.on_tap = [this]() { setState([this]() { focused_field_ = 3; }); };
            lbl_gp.child = container({
                .color = dark ? 0xFF1A1C22 : 0xFFF3F4F8,
                .border_radius = BorderRadius::circular(9.0f),
                .border = Border(focused_field_ == 3 ? 0xFFFF9500 : (dark ? 0x22FFFFFF : 0x18000000), 1.0f),
                .align = Alignment::CenterLeft,
                .width = 200_px,
                .height = 32_px,
                .padding = StyleInsets::symmetric(0_px, 10_px),
                .child = text(alarm_label_str_.empty() ? i18n::tr("Alarm name...") : (alarm_label_str_ + (focused_field_ == 3 ? "|" : "")), {
                    .color = alarm_label_str_.empty() ? theme.disabled_text : theme.text,
                    .font_size = 12.5f,
                }),
            });

            // Day-of-week pills (S M T W T F S)
            static constexpr const char* kDayLetters[] = {"S", "M", "T", "W", "T", "F", "S"};
            std::vector<WidgetPtr> day_pills;
            for (int d = 0; d < 7; ++d) {
                bool on = alarm_days_[d];
                GestureDetectorProps dp;
                dp.hit_test_behavior = HitTestBehavior::Opaque;
                dp.cursor_type = SystemCursor::Pointer;
                dp.on_tap = [this, d]() { setState([this, d]() { alarm_days_[d] = !alarm_days_[d]; }); };
                dp.child = container({
                    .color = on ? 0xFFFF9500 : (dark ? 0x16FFFFFF : 0x0E000000),
                    .border_radius = BorderRadius::circular(13.0f),
                    .align = Alignment::Center,
                    .width = 26_px,
                    .height = 26_px,
                    .child = text(kDayLetters[d], {
                        .color = on ? 0xFFFFFFFF : theme.disabled_text,
                        .font_size = 11.5f,
                        .font_weight = FontWeight::SemiBold,
                    }),
                });
                day_pills.push_back(std::make_shared<GestureDetector>(dp));
            }

            GestureDetectorProps save_gp;
            save_gp.hit_test_behavior = HitTestBehavior::Opaque;
            save_gp.cursor_type = SystemCursor::Pointer;
            save_gp.on_tap = [this]() { saveNewAlarm(); };
            save_gp.child = container({
                .color = 0xFFFF9500,
                .border_radius = BorderRadius::circular(10.0f),
                .padding = StyleInsets::symmetric(8_px, 18_px),
                .child = text(i18n::tr("Save Alarm"), {.color = 0xFFFFFFFF, .font_size = 12.5f, .font_weight = FontWeight::SemiBold}),
            });

            items.push_back(container({
                .color = dark ? theme.second_background : 0xFFFFFFFF,
                .border_radius = BorderRadius::circular(16.0f),
                .border = Border(theme_colors::withAlpha(0xFFFF9500, 0.5f), 1.0f),
                .width = 100_pct,
                .padding = StyleInsets::all(18_px),
                .margin = StyleInsets::only(0_px, 0_px, 16_px, 0_px),
                .child = row({
                    .justify_content = Justify::SpaceBetween,
                    .align_items = Align::Center,
                    .gap = 18.0f,
                    .width = 100_pct,
                    .children = {
                        row({
                            .align_items = Align::Center,
                            .gap = 8.0f,
                            .children = {
                                makeTimeDrum(alarm_h_str_, "Hour", 1, 1, 12),
                                text(":", {.color = theme.text, .font_size = 26.0f, .font_weight = FontWeight::Bold}),
                                makeTimeDrum(alarm_m_str_, "Min",  2, 0, 59),
                                container({
                                    .margin = StyleInsets::only(0_px, 0_px, 12_px, 6_px),
                                    .child = column({
                                        .gap = 5.0f,
                                        .children = { makeAmPm(i18n::tr("AM"), false), makeAmPm(i18n::tr("PM"), true) },
                                    }),
                                }),
                            },
                        }),
                        column({
                            .align_items = Align::End,
                            .gap = 10.0f,
                            .children = {
                                row({
                                    .align_items = Align::Center,
                                    .gap = 10.0f,
                                    .children = {
                                        std::make_shared<GestureDetector>(lbl_gp),
                                        std::make_shared<GestureDetector>(save_gp),
                                    },
                                }),
                                row({
                                    .align_items = Align::Center,
                                    .gap = 6.0f,
                                    .children = std::move(day_pills),
                                }),
                                text(i18n::tr("Click any box to type exact time, or scroll with mouse wheel"), {
                                    .color = theme.disabled_text, .font_size = 11.0f,
                                }),
                            },
                        }),
                    },
                }),
            }));
        }

        // 2-column alarm cards
        for (size_t i = 0; i < alarms_.size(); i += 2) {
            std::vector<WidgetPtr> pair_cards;
            for (size_t j = i; j < std::min(i + 2, alarms_.size()); ++j) {
                const auto& a = alarms_[j];
                auto [tstr, ap] = ClockEngine::formatAlarmTime(a.hour_24, a.minute);
                float sp = switch_pos_.count(a.id) ? switch_pos_[a.id] : (a.enabled ? 1.0f : 0.0f);

                GestureDetectorProps sw_gp;
                sw_gp.hit_test_behavior = HitTestBehavior::Opaque;
                sw_gp.cursor_type = SystemCursor::Pointer;
                int aid = a.id;
                sw_gp.on_tap = [this, aid]() {
                    setState([this, aid]() {
                        for (auto& al : alarms_) {
                            if (al.id == aid) { al.enabled = !al.enabled; break; }
                        }
                    });
                };
                sw_gp.child = dials::springToggleSwitch(sp, theme);

                std::vector<WidgetPtr> right_controls;
                if (edit_anim_ > 0.05f) {
                    GestureDetectorProps del_gp;
                    del_gp.hit_test_behavior = HitTestBehavior::Opaque;
                    del_gp.cursor_type = SystemCursor::Pointer;
                    del_gp.on_tap = [this, aid]() {
                        setState([this, aid]() {
                            alarms_.erase(std::remove_if(alarms_.begin(), alarms_.end(),
                                [aid](const AlarmItem& x) { return x.id == aid; }), alarms_.end());
                        });
                    };
                    del_gp.child = container({
                        .color = 0xFFFF453A,
                        .border_radius = BorderRadius::circular(11.0f),
                        .align = Alignment::Center,
                        .width = 22_px,
                        .height = 22_px,
                        .child = dials::minusGlyph(0xFFFFFFFF, 10.0f),
                    });
                    right_controls.push_back(std::make_shared<GestureDetector>(del_gp));
                }
                right_controls.push_back(std::make_shared<GestureDetector>(sw_gp));

                pair_cards.push_back(expanded(container({
                    .color = dark ? theme_colors::withAlpha(theme.second_background, 0.72f) : 0xFFFFFFFF,
                    .border_radius = BorderRadius::circular(16.0f),
                    .border = Border(dark ? 0x1CFFFFFF : 0x14000000, 1.0f),
                    .padding = StyleInsets::all(18_px),
                    .child = row({
                        .justify_content = Justify::SpaceBetween,
                        .align_items = Align::Center,
                        .width = 100_pct,
                        .children = maybeMirror({
                            column({
                                .gap = 4.0f,
                                .children = {
                                    row({
                                        .align_items = Align::Baseline,
                                        .gap = 5.0f,
                                        .children = {
                                            text(tstr, {
                                                .color = a.enabled ? theme.text : theme.disabled_text,
                                                .font_size = 34.0f,
                                                .font_weight = FontWeight::Light,
                                            }),
                                            text(ap, {
                                                .color = theme.disabled_text,
                                                .font_size = 15.0f,
                                                .font_weight = FontWeight::Medium,
                                            }),
                                        },
                                    }),
                                    text(a.label + "  ·  " + a.repeat, {
                                        .color = theme.disabled_text,
                                        .font_size = 12.5f,
                                    }),
                                },
                            }),
                            row({
                                .align_items = Align::Center,
                                .gap = 10.0f,
                                .children = maybeMirror(std::move(right_controls), i18n::is_rtl()),
                            }),
                        }, i18n::is_rtl()),
                    }),
                })));
            }
            if (pair_cards.size() == 1) {
                pair_cards.push_back(expanded(container({})));
            }
            items.push_back(row({
                .gap = 14.0f,
                .width = 100_pct,
                .children = maybeMirror(std::move(pair_cards), i18n::is_rtl()),
            }));
        }

        return column({
            .gap = 14.0f,
            .width = 100_pct,
            .children = std::move(items),
        });
    }

    // ── Tab 2: Precision Chronograph Stopwatch ──
    WidgetPtr buildStopwatchTab(const ThemeData& theme) {
        const bool dark = theme.is_dark;
        const double total_s = currentStopwatchSec();
        const double lap_s   = total_s - sw_lap_start_;

        auto makeRoundBtn = [&](std::string lbl, Color bg, Color fg, std::function<void()> cb) {
            GestureDetectorProps gp;
            gp.hit_test_behavior = HitTestBehavior::Opaque;
            gp.cursor_type = SystemCursor::Pointer;
            gp.on_tap = std::move(cb);
            gp.child = container({
                .color = bg,
                .border_radius = BorderRadius::circular(34.0f),
                .border = Border(theme_colors::withAlpha(fg, 0.35f), 1.5f),
                .align = Alignment::Center,
                .width = 68_px,
                .height = 68_px,
                .child = text(std::move(lbl), {
                    .color = fg,
                    .font_size = 13.5f,
                    .font_weight = FontWeight::SemiBold,
                }),
            });
            return std::make_shared<GestureDetector>(gp);
        };

        auto left_panel = column({
            .align_items = Align::Center,
            .gap = 18_px,
            .children = {
                dials::stopwatchDial(total_s, lap_s, sw_running_, theme, 250.0f),
                text(ClockEngine::formatStopwatch(total_s), {
                    .color = theme.text,
                    .font_size = 36.0f,
                    .font_weight = FontWeight::Light,
                }),
                row({
                    .align_items = Align::Center,
                    .gap = 28.0f,
                    .children = maybeMirror({
                        makeRoundBtn(sw_running_ ? i18n::tr("Lap") : i18n::tr("Reset"),
                                     dark ? 0x1EFFFFFF : 0x14000000,
                                     theme.text,
                                     [this]() { lapOrResetStopwatch(); }),
                        makeRoundBtn(sw_running_ ? i18n::tr("Stop") : i18n::tr("Start"),
                                     sw_running_ ? theme_colors::withAlpha(0xFFFF453A, 0.22f)
                                                 : theme_colors::withAlpha(0xFF34C759, 0.22f),
                                     sw_running_ ? 0xFFFF453A : 0xFF34C759,
                                     [this]() { toggleStopwatch(); }),
                    }, i18n::is_rtl()),
                }),
            },
        });

        // Laps list
        double min_lap = 1e18, max_lap = -1.0;
        if (sw_laps_.size() >= 2) {
            for (const auto& l : sw_laps_) {
                min_lap = std::min(min_lap, l.lap_seconds);
                max_lap = std::max(max_lap, l.lap_seconds);
            }
        }

        std::vector<WidgetPtr> lap_rows;
        lap_rows.push_back(text(i18n::tr("Laps"), {
            .color = theme.disabled_text, .font_size = 13.0f, .font_weight = FontWeight::SemiBold,
        }));
        if (sw_laps_.empty()) {
            lap_rows.push_back(container({
                .padding = StyleInsets::symmetric(24_px, 0_px),
                .child = text(i18n::tr("Press Start and tap Lap to record splits"), {
                    .color = theme.disabled_text, .font_size = 13.0f,
                }),
            }));
        } else {
            for (const auto& l : sw_laps_) {
                Color lc = theme.text;
                if (sw_laps_.size() >= 2) {
                    if (std::abs(l.lap_seconds - min_lap) < 1e-4) lc = 0xFF34C759;
                    else if (std::abs(l.lap_seconds - max_lap) < 1e-4) lc = 0xFFFF453A;
                }
                lap_rows.push_back(container({
                    .width = 100_pct,
                    .padding = StyleInsets::symmetric(9_px, 4_px),
                    .child = row({
                        .justify_content = Justify::SpaceBetween,
                        .align_items = Align::Center,
                        .width = 100_pct,
                        .children = maybeMirror({
                            text(i18n::tr("Lap ") + std::to_string(l.index), {.color = lc, .font_size = 13.5f, .font_weight = FontWeight::Medium}),
                            text(ClockEngine::formatStopwatch(l.lap_seconds), {.color = lc, .font_size = 14.0f, .font_weight = FontWeight::SemiBold}),
                            text(ClockEngine::formatStopwatch(l.total_seconds), {.color = theme.disabled_text, .font_size = 12.5f}),
                        }, i18n::is_rtl()),
                    }),
                }));
                lap_rows.push_back(container({
                    .color = dark ? 0x14FFFFFF : 0x0F000000,
                    .width = 100_pct,
                    .height = 1_px,
                }));
            }
        }

        auto right_panel = expanded(container({
            .color = dark ? theme_colors::withAlpha(theme.second_background, 0.55f) : 0xFFFFFFFF,
            .border_radius = BorderRadius::circular(16.0f),
            .border = Border(dark ? 0x1AFFFFFF : 0x12000000, 1.0f),
            .clip_content = true,
            .height = 100_pct,
            .padding = StyleInsets::all(18_px),
            .child = scrollView(column({
                .gap = 4.0f,
                .width = 100_pct,
                .children = std::move(lap_rows),
            })),
        }));

        return row({
            .align_items = Align::Start,
            .gap = 28.0f,
            .width = 100_pct,
            .height = 100_pct,
            .children = maybeMirror({
                container({.align = Alignment::Center, .width = 300_px, .child = left_panel}),
                right_panel,
            }, i18n::is_rtl()),
        });
    }

    // ── Tab 3: Animated Countdown Timers ──
    WidgetPtr buildTimersTab(const ThemeData& theme) {
        const bool dark = theme.is_dark;
        const float frac = (timer_total_sec_ > 0.0)
            ? static_cast<float>(timer_rem_sec_ / timer_total_sec_) : 0.0f;

        auto makePreset = [&](std::string lbl, int secs) {
            bool active = (!timer_running_ && std::abs(timer_total_sec_ - static_cast<double>(secs)) < 0.5);
            GestureDetectorProps gp;
            gp.hit_test_behavior = HitTestBehavior::Opaque;
            gp.cursor_type = SystemCursor::Pointer;
            gp.on_tap = [this, secs]() { setTimerPreset(secs); };
            gp.child = container({
                .color = active ? 0xFFFF9500 : (dark ? 0x1AFFFFFF : 0x0F000000),
                .border_radius = BorderRadius::circular(10.0f),
                .padding = StyleInsets::symmetric(7_px, 14_px),
                .child = text(std::move(lbl), {
                    .color = active ? 0xFFFFFFFF : theme.text,
                    .font_size = 12.5f,
                    .font_weight = FontWeight::Medium,
                }),
            });
            return std::make_shared<GestureDetector>(gp);
        };

        auto makeRoundBtn = [&](std::string lbl, Color bg, Color fg, std::function<void()> cb) {
            GestureDetectorProps gp;
            gp.hit_test_behavior = HitTestBehavior::Opaque;
            gp.cursor_type = SystemCursor::Pointer;
            gp.on_tap = std::move(cb);
            gp.child = container({
                .color = bg,
                .border_radius = BorderRadius::circular(34.0f),
                .border = Border(theme_colors::withAlpha(fg, 0.35f), 1.5f),
                .align = Alignment::Center,
                .width = 68_px,
                .height = 68_px,
                .child = text(std::move(lbl), {
                    .color = fg,
                    .font_size = 13.5f,
                    .font_weight = FontWeight::SemiBold,
                }),
            });
            return std::make_shared<GestureDetector>(gp);
        };

        auto ring_center = container({
            .align = Alignment::Center,
            .width = 250_px,
            .height = 250_px,
            .child = column({
                .align_items = Align::Center,
                .gap = 6.0f,
                .children = {
                    text(timer_finished_ ? "00:00" : ClockEngine::formatTimer(timer_rem_sec_), {
                        .color = timer_finished_ ? 0xFFFF453A : theme.text,
                        .font_size = 44.0f,
                        .font_weight = FontWeight::Light,
                    }),
                    text(timer_finished_
                             ? i18n::tr("Time's Up!")
                             : (timer_running_ ? (i18n::tr("Ends at ") + ClockEngine::formatEndTime(timer_rem_sec_)) : i18n::tr("Ready")),
                         {
                             .color = timer_finished_ ? 0xFFFF453A : theme.disabled_text,
                             .font_size = 13.0f,
                             .font_weight = FontWeight::Medium,
                         }),
                },
            }),
        });

        // Custom button pill
        GestureDetectorProps custom_btn_gp;
        custom_btn_gp.hit_test_behavior = HitTestBehavior::Opaque;
        custom_btn_gp.cursor_type = SystemCursor::Pointer;
        custom_btn_gp.on_tap = [this]() {
            setState([this]() {
                timer_custom_open_ = !timer_custom_open_;
                if (timer_custom_open_) {
                    custom_h_str_ = pad2(timer_set_h_);
                    custom_m_str_ = pad2(timer_set_m_);
                    custom_s_str_ = pad2(timer_set_s_);
                    focused_field_ = 5; // Focus Minutes immediately
                } else {
                    focused_field_ = 0;
                }
            });
        };
        custom_btn_gp.child = container({
            .color = timer_custom_open_ ? 0xFFFF9500 : (dark ? 0x1AFFFFFF : 0x0F000000),
            .border_radius = BorderRadius::circular(10.0f),
            .border = Border(timer_custom_open_ ? 0xFFFF9500 : (dark ? 0x26FFFFFF : 0x18000000), 1.0f),
            .padding = StyleInsets::symmetric(7_px, 14_px),
            .child = text(i18n::tr("Custom"), {
                .color = timer_custom_open_ ? 0xFFFFFFFF : theme.text,
                .font_size = 12.5f,
                .font_weight = FontWeight::SemiBold,
            }),
        });

        std::vector<WidgetPtr> timer_col_children = {
            container({
                .width = 250_px,
                .height = 250_px,
                .child = stack({
                    .children = {
                        dials::timerRing(frac, timer_running_, timer_finished_, anim_time_, theme, 250.0f),
                        positioned({
                            .child = ring_center,
                            .top = 0_px,
                            .left = 0_px,
                        }),
                    },
                }),
            }),
            row({
                .align_items = Align::Center,
                .gap = 8.0f,
                .children = maybeMirror({
                    makePreset("1m",  60),
                    makePreset("3m",  180),
                    makePreset("5m",  300),
                    makePreset("10m", 600),
                    makePreset("15m", 900),
                    makePreset("30m", 1800),
                    makePreset("1h",  3600),
                    std::make_shared<GestureDetector>(custom_btn_gp),
                }, i18n::is_rtl()),
            }),
        };

        // Inline Custom HH : MM : SS direct input & mouse-wheel picker
        if (timer_custom_open_) {
            auto makeTimerField = [&](std::string& sref, const std::string& unit, int fid, int max_v) {
                bool foc = (focused_field_ == fid);
                auto bump = [this, &sref, max_v](int delta) {
                    setState([&sref, max_v, delta]() {
                        int span = max_v + 1;
                        int cur = safeParseInt(sref, 0, 0, max_v);
                        sref = pad2(((cur + delta) % span + span) % span);
                    });
                };
                GestureDetectorProps fgp;
                fgp.hit_test_behavior = HitTestBehavior::Opaque;
                fgp.cursor_type = SystemCursor::Text;
                fgp.on_tap = [this, fid]() { setState([this, fid]() { focused_field_ = fid; }); };
                fgp.on_scroll = [bump](float, float dy) { bump(dy > 0.0f ? 1 : -1); };
                fgp.child = container({
                    .color = dark ? 0xFF1A1C22 : 0xFFF3F4F8,
                    .border_radius = BorderRadius::circular(10.0f),
                    .border = Border(foc ? 0xFFFF9500 : (dark ? 0x24FFFFFF : 0x1A000000), foc ? 1.5f : 1.0f),
                    .align = Alignment::Center,
                    .width = 58_px,
                    .height = 38_px,
                    .child = text(sref.empty() ? "00" : (sref + (foc ? "|" : "")), {
                        .color = theme.text, .font_size = 20.0f, .font_weight = FontWeight::SemiBold,
                    }),
                });
                return column({
                    .align_items = Align::Center,
                    .gap = 3.0f,
                    .children = {
                        std::make_shared<GestureDetector>(fgp),
                        text(unit, {.color = theme.disabled_text, .font_size = 10.5f}),
                    },
                });
            };

            GestureDetectorProps set_gp;
            set_gp.hit_test_behavior = HitTestBehavior::Opaque;
            set_gp.cursor_type = SystemCursor::Pointer;
            set_gp.on_tap = [this]() { applyCustomTimer(); };
            set_gp.child = container({
                .color = 0xFFFF9500,
                .border_radius = BorderRadius::circular(10.0f),
                .padding = StyleInsets::symmetric(9_px, 18_px),
                .child = text(i18n::tr("Set Timer"), {.color = 0xFFFFFFFF, .font_size = 12.5f, .font_weight = FontWeight::SemiBold}),
            });

            timer_col_children.push_back(container({
                .color = dark ? theme.second_background : 0xFFFFFFFF,
                .border_radius = BorderRadius::circular(14.0f),
                .border = Border(theme_colors::withAlpha(0xFFFF9500, 0.45f), 1.0f),
                .padding = StyleInsets::symmetric(12_px, 18_px),
                .child = row({
                    .align_items = Align::Center,
                    .gap = 10.0f,
                    .children = {
                        makeTimerField(custom_h_str_, "Hours",   4, 99),
                        text(":", {.color = theme.text, .font_size = 20.0f, .font_weight = FontWeight::Bold}),
                        makeTimerField(custom_m_str_, "Minutes", 5, 59),
                        text(":", {.color = theme.text, .font_size = 20.0f, .font_weight = FontWeight::Bold}),
                        makeTimerField(custom_s_str_, "Seconds", 6, 59),
                        container({.width = 8_px, .height = 1_px}),
                        std::make_shared<GestureDetector>(set_gp),
                    },
                }),
            }));
        }

        timer_col_children.push_back(row({
            .align_items = Align::Center,
            .gap = 32.0f,
            .children = maybeMirror({
                makeRoundBtn(i18n::tr("Reset"),
                             dark ? 0x1EFFFFFF : 0x14000000,
                             theme.text,
                             [this]() { resetTimer(); }),
                makeRoundBtn(timer_finished_ ? i18n::tr("Done") : (timer_running_ ? i18n::tr("Pause") : i18n::tr("Start")),
                             timer_running_ ? theme_colors::withAlpha(0xFFFF9500, 0.22f)
                                            : theme_colors::withAlpha(0xFF34C759, 0.22f),
                             timer_running_ ? 0xFFFF9500 : 0xFF34C759,
                             [this]() { toggleTimer(); }),
            }, i18n::is_rtl()),
        }));

        return container({
            .align = Alignment::Center,
            .width = 100_pct,
            .child = column({
                .align_items = Align::Center,
                .gap = 18.0f,
                .children = std::move(timer_col_children),
            }),
        });
    }

    WidgetPtr buildActiveTab(const ThemeData& theme) {
        switch (current_tab_) {
            case 0: return buildWorldClockTab(theme);
            case 1: return buildAlarmsTab(theme);
            case 2: return buildStopwatchTab(theme);
            case 3: return buildTimersTab(theme);
            default: return buildWorldClockTab(theme);
        }
    }

    WidgetPtr build(BuildContext&) override {
        return themeBuilder([this](BuildContext&, const ThemeData& theme) -> WidgetPtr {
            global_menu_.sync_state(buildMenuState());

            float cur_w = static_cast<float>(win_w_);
            if (App::instance()) {
                Size live = App::instance()->window().getSize();
                if (live.width > 0.0f) cur_w = live.width;
            }

            // Symmetric left leading (86px + 20px margins = 106px) & right Sovereign CSD (~102px)
            // keeps the 4-tab spring segmented control mathematically dead-center across all tabs.
            const float avail_w = std::max(320.0f, cur_w - 212.0f);
            const float seg_w   = std::clamp((avail_w - 24.0f) / 4.0f, 84.0f, 108.0f);

            auto tab_switcher = std::make_shared<SovereignSegmentedControl>(
                std::vector<std::string>{
                    i18n::tr("World Clock"),
                    i18n::tr("Alarms"),
                    i18n::tr("Stopwatch"),
                    i18n::tr("Timers"),
                },
                current_tab_,
                theme,
                seg_w,
                30.0f,
                [this](int idx) { switchTab(idx); });

            auto make_drag_zone = []() -> WidgetPtr {
                GestureDetectorProps gp;
                gp.hit_test_behavior = HitTestBehavior::Opaque;
                gp.child = container(ContainerProps{.height = StyleValue::percent(100.0f)});
                gp.on_tap_down = [](const TapDownDetails& d) {
                    if (App::instance()) App::instance()->window().beginMove(d.global_position.x, d.global_position.y, 1);
                };
                gp.on_double_tap = []() {
                    if (App::instance()) {
                        auto& w = App::instance()->window();
                        w.setMaximized(!w.isMaximized());
                    }
                };
                return expanded(std::make_shared<GestureDetector>(gp));
            };

            auto centered_tabs = row({
                .align_items = Align::Center,
                .width = StyleValue::point(avail_w),
                .height = 100_pct,
                .children = {
                    make_drag_zone(),
                    tab_switcher,
                    make_drag_zone(),
                },
            });

            auto body = container({
                .width = 100_pct,
                .height = 100_pct,
                .padding = StyleInsets::only(12_px, 22_px, 20_px, 22_px),
                .child = std::make_shared<TabTransitionWidget>(
                    tab_anim_, tab_anim_dir_,
                    (current_tab_ == 2) ? buildActiveTab(theme) : scrollView(buildActiveTab(theme))),
            });

            return windowFrame(WindowFrameProps{
                .content = body,
                .titlebar_leading = buildHeaderLeading(theme),
                .titlebar_title_widget = centered_tabs,
                .title = i18n::tr("Clock"),
                .border_radius = theme.window_radius,
                .border_color = theme.separator,
                .border_width = 1.0f,
                .background_color = theme.background,
                .titlebar_style = TitleBarStyle::Sovereign,
                .enable_resize = true,
            });
        });
    }
};

std::unique_ptr<State> ClockApp::createState() {
    return std::make_unique<ClockAppState>();
}

} // namespace vclock
