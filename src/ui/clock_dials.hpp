#pragma once
/// @file clock_dials.hpp
/// @brief 60fps Skia-painted analog world clocks, precision chronograph, countdown ring, and vector glyphs.

#include "core/clock_engine.hpp"
#include "enki/app/theme.hpp"
#include "enki/rendering/canvas.hpp"
#include "enki/rendering/paint.hpp"
#include "enki/rendering/path.hpp"
#include "enki/widgets/detail/canvas_painter.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

namespace vclock::dials {

using namespace enki;

inline Paint makeStroke(Color c, float w, StrokeCap cap = StrokeCap::Round) {
    Paint p;
    p.setAntiAlias(true);
    p.setStyle(PaintStyle::Stroke);
    p.setStrokeWidth(w);
    p.setStrokeCap(cap);
    p.setStrokeJoin(StrokeJoin::Round);
    p.setColor(c);
    return p;
}

inline Paint makeFill(Color c) {
    Paint p;
    p.setAntiAlias(true);
    p.setStyle(PaintStyle::Fill);
    p.setColor(c);
    return p;
}

inline WidgetPtr plusGlyph(Color color, float size = 13.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            const float cx = sz.width * 0.5f, cy = sz.height * 0.5f, r = sz.width * 0.34f;
            Path p;
            p.moveTo(cx - r, cy); p.lineTo(cx + r, cy);
            p.moveTo(cx, cy - r); p.lineTo(cx, cy + r);
            c.drawPath(p, makeStroke(color, 1.55f));
        },
        .width  = StyleValue::point(size),
        .height = StyleValue::point(size),
    });
}

inline WidgetPtr minusGlyph(Color color, float size = 10.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            const float cx = sz.width * 0.5f, cy = sz.height * 0.5f, r = sz.width * 0.34f;
            c.drawLine(Point{cx - r, cy}, Point{cx + r, cy}, makeStroke(color, 1.7f));
        },
        .width  = StyleValue::point(size),
        .height = StyleValue::point(size),
    });
}

/// 60fps World Clock Analog Dial with twinkling starry night face & continuous sweep second hand.
inline WidgetPtr worldClockDial(const CityTimeSnapshot& snap, double anim_time,
                                uint32_t star_seed, float size = 132.0f) {
    return detail::canvasPainter({
        .painter = [snap, anim_time, star_seed](Canvas& c, Size sz) {
            const float side = std::min(sz.width, sz.height);
            const float cx = sz.width * 0.5f;
            const float cy = sz.height * 0.5f;
            const float r  = side * 0.46f;
            const bool night = snap.is_night;

            // 1. Soft drop shadow
            c.drawCircleShadow(Point{cx, cy}, r, night ? 0x66000000 : 0x38000000, 8.0f, Point{0.0f, 3.0f});

            // 2. Dial face gradient
            Paint face;
            face.setAntiAlias(true);
            if (night) {
                face.setShader(Gradient::radial(
                    Point{cx, cy - r * 0.2f}, r * 1.15f,
                    {0xFF1D2845, 0xFF121A30, 0xFF0D1324},
                    {0.0f, 0.65f, 1.0f}));
            } else {
                face.setShader(Gradient::radial(
                    Point{cx, cy - r * 0.25f}, r * 1.15f,
                    {0xFFF9FAFC, 0xFFECEFF4, 0xFFDDE2EA},
                    {0.0f, 0.72f, 1.0f}));
            }
            c.drawCircle(Point{cx, cy}, r, face);

            // 3. Subtle starry night field with smooth twinkling
            if (night) {
                c.save();
                c.clipOval(Rect{cx - r, cy - r, r * 2.0f, r * 2.0f}, true);
                uint32_t s = star_seed * 2654435761u + 97u;
                for (int i = 0; i < 24; ++i) {
                    s = s * 1664525u + 1013904223u;
                    float rx = (static_cast<float>(s & 0xFFFFu) / 65535.0f) * 2.0f - 1.0f;
                    s = s * 1664525u + 1013904223u;
                    float ry = (static_cast<float>(s & 0xFFFFu) / 65535.0f) * 2.0f - 1.0f;
                    if (rx * rx + ry * ry > 0.86f) continue;

                    float phase = static_cast<float>(i) * 1.37f;
                    float twinkle = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(static_cast<float>(anim_time) * 1.9f + phase));
                    float star_r = (i % 4 == 0) ? 1.15f : 0.75f;
                    c.drawCircle(Point{cx + rx * r * 0.90f, cy + ry * r * 0.90f},
                                 star_r, makeFill(theme_colors::withAlpha(0xFFE2E8F0, twinkle * 0.75f)));
                }
                c.restore();
            }

            // 4. Outer metallic bezel rim
            c.drawCircle(Point{cx, cy}, r, makeStroke(night ? 0x2EFFFFFF : 0x26000000, 1.2f));

            // 5. 60 Minute/Hour Tick Marks
            const Color major_tick = night ? 0xB8FFFFFF : 0xA81D1D1F;
            const Color minor_tick = night ? 0x3CFFFFFF : 0x331D1D1F;
            for (int i = 0; i < 60; ++i) {
                float angle = (static_cast<float>(i) * 6.0f - 90.0f) * std::numbers::pi_v<float> / 180.0f;
                bool is_hour = (i % 5 == 0);
                float r_out = r * 0.93f;
                float r_in  = r * (is_hour ? 0.84f : 0.89f);
                c.drawLine(
                    Point{cx + std::cos(angle) * r_in,  cy + std::sin(angle) * r_in},
                    Point{cx + std::cos(angle) * r_out, cy + std::sin(angle) * r_out},
                    makeStroke(is_hour ? major_tick : minor_tick, is_hour ? 1.4f : 0.8f));
            }

            // 6. Numerals 1..12
            const Color num_col = night ? 0xFFF1F5F9 : 0xFF1D1D1F;
            Paint num_paint = makeFill(num_col);
            const float font_sz = side * 0.095f;
            const float num_r   = r * 0.71f;
            for (int h = 1; h <= 12; ++h) {
                float angle = (static_cast<float>(h) * 30.0f - 90.0f) * std::numbers::pi_v<float> / 180.0f;
                std::string s = std::to_string(h);
                Rect tb = c.measureTextBounds(s, font_sz, nullptr, true);
                float nx = cx + std::cos(angle) * num_r - (tb.x + tb.width * 0.5f);
                float ny = cy + std::sin(angle) * num_r - (tb.y + tb.height * 0.5f);
                c.drawText(s, Point{nx, ny}, num_paint, font_sz, nullptr, true);
            }

            // 7. Continuous-sweep hand angles
            const double sec_f  = static_cast<double>(snap.second) + snap.sub_second;
            const double min_f  = static_cast<double>(snap.minute) + sec_f / 60.0;
            const double hour_f = static_cast<double>(snap.hour_12 % 12) + min_f / 60.0;

            const float hour_ang = static_cast<float>(hour_f * 30.0 - 90.0) * std::numbers::pi_v<float> / 180.0f;
            const float min_ang  = static_cast<float>(min_f  *  6.0 - 90.0) * std::numbers::pi_v<float> / 180.0f;
            const float sec_ang  = static_cast<float>(sec_f  *  6.0 - 90.0) * std::numbers::pi_v<float> / 180.0f;

            const Color main_hand = night ? 0xFFF8FAFC : 0xFF1D1D1F;
            const Color sec_hand  = 0xFFFF9500;

            // Hour hand
            c.drawLine(
                Point{cx - std::cos(hour_ang) * r * 0.12f, cy - std::sin(hour_ang) * r * 0.12f},
                Point{cx + std::cos(hour_ang) * r * 0.50f, cy + std::sin(hour_ang) * r * 0.50f},
                makeStroke(main_hand, side * 0.028f));

            // Minute hand
            c.drawLine(
                Point{cx - std::cos(min_ang) * r * 0.14f, cy - std::sin(min_ang) * r * 0.14f},
                Point{cx + std::cos(min_ang) * r * 0.74f, cy + std::sin(min_ang) * r * 0.74f},
                makeStroke(main_hand, side * 0.020f));

            // Smooth continuous-sweep second hand with counterweight
            c.drawLine(
                Point{cx - std::cos(sec_ang) * r * 0.22f, cy - std::sin(sec_ang) * r * 0.22f},
                Point{cx + std::cos(sec_ang) * r * 0.86f, cy + std::sin(sec_ang) * r * 0.86f},
                makeStroke(sec_hand, side * 0.011f));

            // Center cap
            c.drawCircle(Point{cx, cy}, side * 0.028f, makeFill(sec_hand));
            c.drawCircle(Point{cx, cy}, side * 0.012f, makeFill(night ? 0xFF0E1529 : 0xFFFFFFFF));
        },
        .width  = StyleValue::point(size),
        .height = StyleValue::point(size),
    });
}

/// 60fps Precision Chronograph Dial for Stopwatch tab
inline WidgetPtr stopwatchDial(double elapsed_sec, double lap_sec, bool running,
                               const ThemeData& theme, float size = 246.0f) {
    return detail::canvasPainter({
        .painter = [elapsed_sec, lap_sec, running, theme](Canvas& c, Size sz) {
            const float side = std::min(sz.width, sz.height);
            const float cx = sz.width * 0.5f;
            const float cy = sz.height * 0.5f;
            const float r  = side * 0.45f;
            const bool dark = theme.is_dark;

            // Dial surface
            c.drawCircle(Point{cx, cy}, r,
                         makeFill(dark ? theme_colors::withAlpha(theme.second_background, 0.55f) : 0xFFFFFFFF));
            c.drawCircle(Point{cx, cy}, r, makeStroke(dark ? 0x22FFFFFF : 0x18000000, 1.2f));

            // 240 quarter-second precision ticks
            for (int i = 0; i < 240; ++i) {
                float deg = static_cast<float>(i) * 1.5f - 90.0f;
                float rad = deg * std::numbers::pi_v<float> / 180.0f;
                bool is_5s = (i % 20 == 0);
                bool is_1s = (i % 4 == 0);
                float r_out = r * 0.94f;
                float r_in  = r * (is_5s ? 0.82f : (is_1s ? 0.87f : 0.905f));
                Color tc = is_5s
                    ? (dark ? 0xE6FFFFFF : 0xDD1D1D1F)
                    : (is_1s ? (dark ? 0x77FFFFFF : 0x661D1D1F) : (dark ? 0x2EFFFFFF : 0x261D1D1F));
                c.drawLine(
                    Point{cx + std::cos(rad) * r_in,  cy + std::sin(rad) * r_in},
                    Point{cx + std::cos(rad) * r_out, cy + std::sin(rad) * r_out},
                    makeStroke(tc, is_5s ? 1.8f : (is_1s ? 1.1f : 0.7f)));
            }

            // Numerals 5..60
            Paint num_p = makeFill(dark ? 0xFFD4DAE4 : 0xFF374151);
            const float nsz = side * 0.056f;
            const float nr  = r * 0.71f;
            for (int n = 5; n <= 60; n += 5) {
                float rad = (static_cast<float>(n) * 6.0f - 90.0f) * std::numbers::pi_v<float> / 180.0f;
                std::string s = std::to_string(n);
                Rect tb = c.measureTextBounds(s, nsz, nullptr, true);
                c.drawText(s, Point{cx + std::cos(rad) * nr - (tb.x + tb.width * 0.5f),
                                    cy + std::sin(rad) * nr - (tb.y + tb.height * 0.5f)},
                           num_p, nsz, nullptr, true);
            }

            // Top 30-minute sub-dial
            const float sub_cy = cy - r * 0.34f;
            const float sub_r  = r * 0.21f;
            c.drawCircle(Point{cx, sub_cy}, sub_r, makeStroke(dark ? 0x26FFFFFF : 0x20000000, 1.0f));
            for (int i = 0; i < 30; ++i) {
                float rad = (static_cast<float>(i) * 12.0f - 90.0f) * std::numbers::pi_v<float> / 180.0f;
                bool maj = (i % 5 == 0);
                c.drawLine(
                    Point{cx + std::cos(rad) * sub_r * (maj ? 0.74f : 0.85f),
                          sub_cy + std::sin(rad) * sub_r * (maj ? 0.74f : 0.85f)},
                    Point{cx + std::cos(rad) * sub_r * 0.94f,
                          sub_cy + std::sin(rad) * sub_r * 0.94f},
                    makeStroke(dark ? 0x88FFFFFF : 0x88000000, maj ? 1.2f : 0.7f));
            }
            float min_ang = static_cast<float>(std::fmod(elapsed_sec / 60.0, 30.0) * 12.0 - 90.0) * std::numbers::pi_v<float> / 180.0f;
            c.drawLine(Point{cx, sub_cy},
                       Point{cx + std::cos(min_ang) * sub_r * 0.76f, sub_cy + std::sin(min_ang) * sub_r * 0.76f},
                       makeStroke(0xFFFF9500, 1.6f));
            c.drawCircle(Point{cx, sub_cy}, 2.5f, makeFill(0xFFFF9500));

            // Glowing trail arc when running
            const double sec_mod = std::fmod(elapsed_sec, 60.0);
            const float sweep_deg = static_cast<float>(sec_mod * 6.0);
            if (running && elapsed_sec > 0.05) {
                Rect trail_r{cx - r * 0.89f, cy - r * 0.89f, r * 1.78f, r * 1.78f};
                float trail_span = static_cast<float>(std::min(42.0, elapsed_sec * 6.0));
                c.drawArc(trail_r, sweep_deg - 90.0f - trail_span, trail_span, false,
                          makeStroke(theme_colors::withAlpha(0xFFFF9500, 0.22f), 4.0f));
            }

            // Secondary lap hand (blue) when lap differs from total
            if (lap_sec > 0.001 && std::abs(lap_sec - elapsed_sec) > 0.01) {
                float lap_ang = static_cast<float>(std::fmod(lap_sec, 60.0) * 6.0 - 90.0) * std::numbers::pi_v<float> / 180.0f;
                c.drawLine(
                    Point{cx - std::cos(lap_ang) * r * 0.16f, cy - std::sin(lap_ang) * r * 0.16f},
                    Point{cx + std::cos(lap_ang) * r * 0.84f, cy + std::sin(lap_ang) * r * 0.84f},
                    makeStroke(theme.accent, 1.8f));
            }

            // Main continuous-sweep orange needle
            float main_ang = (sweep_deg - 90.0f) * std::numbers::pi_v<float> / 180.0f;
            c.drawLine(
                Point{cx - std::cos(main_ang) * r * 0.18f, cy - std::sin(main_ang) * r * 0.18f},
                Point{cx + std::cos(main_ang) * r * 0.88f, cy + std::sin(main_ang) * r * 0.88f},
                makeStroke(0xFFFF9500, 2.2f));
            c.drawCircle(Point{cx, cy}, 5.5f, makeFill(0xFFFF9500));
            c.drawCircle(Point{cx, cy}, 2.4f, makeFill(dark ? 0xFF181A20 : 0xFFFFFFFF));
        },
        .width  = StyleValue::point(size),
        .height = StyleValue::point(size),
    });
}

/// 60fps Animated Countdown Ring for Timers tab
inline WidgetPtr timerRing(float fraction, bool running, bool finished, double anim_time,
                           const ThemeData& theme, float size = 248.0f) {
    return detail::canvasPainter({
        .painter = [fraction, running, finished, anim_time, theme](Canvas& c, Size sz) {
            const float side = std::min(sz.width, sz.height);
            const float cx = sz.width * 0.5f;
            const float cy = sz.height * 0.5f;
            const float r  = side * 0.42f;
            const Rect arc_rect{cx - r, cy - r, r * 2.0f, r * 2.0f};
            const bool dark = theme.is_dark;

            // Celebratory pulsing halo when timer reaches 00:00
            if (finished) {
                float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(anim_time) * 6.0f);
                c.drawCircle(Point{cx, cy}, r + 5.0f + pulse * 8.0f,
                             makeStroke(theme_colors::withAlpha(0xFFFF453A, 0.40f * (1.0f - pulse * 0.6f)), 3.0f));
            }

            // Track ring
            c.drawCircle(Point{cx, cy}, r, makeStroke(dark ? 0x20FFFFFF : 0x16000000, 8.5f));

            // Active depleting arc
            float frac = std::clamp(fraction, 0.0f, 1.0f);
            Color ring_col = finished ? 0xFFFF453A : 0xFFFF9500;
            if (frac > 0.001f) {
                float sweep = frac * 360.0f;
                // Soft glow halo behind arc
                if (running) {
                    float breath = 0.20f + 0.12f * std::sin(static_cast<float>(anim_time) * 3.0f);
                    c.drawArc(arc_rect, -90.0f, sweep, false,
                              makeStroke(theme_colors::withAlpha(ring_col, breath), 15.0f));
                }
                c.drawArc(arc_rect, -90.0f, sweep, false, makeStroke(ring_col, 8.5f));

                // Luminous tip orb riding the arc endpoint
                float tip_rad = (-90.0f + sweep) * std::numbers::pi_v<float> / 180.0f;
                Point tip{cx + std::cos(tip_rad) * r, cy + std::sin(tip_rad) * r};
                c.drawCircle(tip, 6.0f, makeFill(0xFFFFFFFF));
                c.drawCircle(tip, 3.6f, makeFill(ring_col));
            }
        },
        .width  = StyleValue::point(size),
        .height = StyleValue::point(size),
    });
}

/// Smoothly animated toggle switch painted in Skia
inline WidgetPtr springToggleSwitch(float progress, const ThemeData& theme) {
    return detail::canvasPainter({
        .painter = [progress, theme](Canvas& c, Size sz) {
            const float p = std::clamp(progress, 0.0f, 1.0f);
            const Rect track{0.0f, 0.0f, sz.width, sz.height};
            const float rad = sz.height * 0.5f;
            const Color off_col = theme.is_dark ? 0xFF393B42 : 0xFFD1D5DB;
            const Color on_col  = 0xFF34C759;
            const Color bg = theme_colors::lerpColor(off_col, on_col, p);

            c.drawRRect(track, BorderRadius::circular(rad), makeFill(bg));

            const float pad = 2.5f;
            const float thumb_d = sz.height - pad * 2.0f;
            const float travel = sz.width - pad * 2.0f - thumb_d;
            const float stretch = std::sin(p * std::numbers::pi_v<float>) * 3.5f;
            const float tx = pad + p * travel - stretch * 0.5f;
            const Rect thumb{tx, pad, thumb_d + stretch, thumb_d};

            c.drawRRectShadow(thumb, BorderRadius::circular(thumb_d * 0.5f), 0x36000000, 3.0f, Point{0.0f, 1.5f});
            c.drawRRect(thumb, BorderRadius::circular(thumb_d * 0.5f), makeFill(0xFFFFFFFF));
        },
        .width  = StyleValue::point(46.0f),
        .height = StyleValue::point(26.0f),
    });
}

} // namespace vclock::dials

