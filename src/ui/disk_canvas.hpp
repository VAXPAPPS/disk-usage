#pragma once
/// @file disk_canvas.hpp
/// @brief 60fps Skia GPU Interactive Multi-Ring Sunburst Chart, Scanning Radar,
///        Volume Capacity Bars, Usage Bars, and Vector Toolbar Icons for VAXP Disk Usage Analyzer.

#include "core/disk_scanner.hpp"
#include "core/i18n.hpp"
#include "enki/app/theme.hpp"
#include "enki/rendering/canvas.hpp"
#include "enki/rendering/color.hpp"
#include "enki/rendering/paint.hpp"
#include "enki/rendering/path.hpp"
#include "enki/widgets/detail/canvas_painter.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

namespace vdu::gfx {

using namespace enki;

inline Color sliceColor(size_t idx) noexcept {
    static constexpr Color kPalette[10] = {
        0xFF3B82F6, // Cobalt Blue
        0xFF10B981, // Emerald
        0xFFF59E0B, // Amber
        0xFFEC4899, // Rose
        0xFF8B5CF6, // Violet
        0xFF06B6D4, // Cyan
        0xFFF97316, // Tangerine
        0xFF14B8A6, // Teal
        0xFF6366F1, // Indigo
        0xFF84CC16, // Lime
    };
    return kPalette[idx % 10];
}

inline Paint makeFill(Color c) {
    Paint p;
    p.setAntiAlias(true);
    p.setStyle(PaintStyle::Fill);
    p.setColor(c);
    return p;
}

inline Paint makeStroke(Color c, float w = 1.4f) {
    Paint p;
    p.setAntiAlias(true);
    p.setStyle(PaintStyle::Stroke);
    p.setStrokeWidth(w);
    p.setStrokeCap(StrokeCap::Round);
    p.setStrokeJoin(StrokeJoin::Round);
    p.setColor(c);
    return p;
}

// ── Sunburst Slice Geometry (Shared by Painter & Pointer Hit-Test) ──

struct SunburstSlice {
    std::shared_ptr<FsNode> node;
    float start_deg = 0.0f; // 0 = 12 o'clock (-90° in Skia coords)
    float sweep_deg = 0.0f;
    float inner_frac = 0.36f;
    float outer_frac = 0.66f;
    Color color      = 0xFF3B82F6;
    int   depth      = 1;
};

inline std::vector<SunburstSlice> buildSunburstLayout(const std::shared_ptr<FsNode>& root, bool apparent) {
    std::vector<SunburstSlice> out;
    if (!root) return out;
    const uint64_t total = root->displayBytes(apparent);
    if (total == 0) return out;

    float angle = 0.0f;
    size_t color_idx = 0;

    // Limit inner ring to top 24 visible slices (>= 1.2 deg) for clean geometry
    for (const auto& child : root->children) {
        uint64_t cb = child->displayBytes(apparent);
        if (cb == 0) continue;
        float sweep = (static_cast<float>(cb) / static_cast<float>(total)) * 360.0f;
        if (sweep < 1.2f) continue;

        Color col = sliceColor(color_idx++);
        SunburstSlice s1;
        s1.node       = child;
        s1.start_deg  = angle;
        s1.sweep_deg  = sweep;
        s1.inner_frac = 0.36f;
        s1.outer_frac = 0.66f;
        s1.color      = col;
        s1.depth      = 1;
        out.push_back(s1);

        // Outer grandchild ring
        if (child->is_dir && !child->children.empty() && sweep >= 4.0f) {
            float sub_angle = angle;
            int sub_count = 0;
            for (const auto& grand : child->children) {
                uint64_t gb = grand->displayBytes(apparent);
                if (gb == 0) continue;
                float g_sweep = (static_cast<float>(gb) / static_cast<float>(total)) * 360.0f;
                if (g_sweep < 1.5f) continue;
                if (sub_angle + g_sweep > angle + sweep) g_sweep = (angle + sweep) - sub_angle;
                if (g_sweep < 1.0f) break;

                SunburstSlice s2;
                s2.node       = grand;
                s2.start_deg  = sub_angle;
                s2.sweep_deg  = g_sweep;
                s2.inner_frac = 0.685f;
                s2.outer_frac = 0.91f;
                s2.color      = theme_colors::withAlpha(col, (sub_count % 2 == 0) ? 0.68f : 0.48f);
                s2.depth      = 2;
                out.push_back(s2);

                sub_angle += g_sweep;
                if (++sub_count >= 14) break;
            }
        }

        angle += sweep;
        if (color_idx >= 24 || angle >= 359.5f) break;
    }

    return out;
}

/// Returns: nullptr if outside, root if inside center hub, or the hit SunburstSlice's node.
inline std::shared_ptr<FsNode> hitTestSunburst(Point local, Size sz,
                                               const std::vector<SunburstSlice>& slices,
                                               bool& out_hit_center) {
    out_hit_center = false;
    const float cx = sz.width * 0.5f;
    const float cy = sz.height * 0.5f;
    const float max_r = std::min(sz.width, sz.height) * 0.46f;
    if (max_r <= 10.0f) return nullptr;

    const float dx = local.x - cx;
    const float dy = local.y - cy;
    const float dist = std::hypot(dx, dy);
    const float r_frac = dist / max_r;

    if (r_frac < 0.35f) {
        out_hit_center = true;
        return nullptr;
    }
    if (r_frac > 0.96f) return nullptr;

    // Angle in degrees clockwise from 12 o'clock (-90°)
    float deg = std::atan2(dy, dx) * (180.0f / std::numbers::pi_v<float>) + 90.0f;
    if (deg < 0.0f) deg += 360.0f;

    for (const auto& s : slices) {
        if (r_frac >= s.inner_frac && r_frac <= s.outer_frac + 0.03f &&
            deg >= s.start_deg && deg <= s.start_deg + s.sweep_deg) {
            return s.node;
        }
    }
    return nullptr;
}

// ── 1. Full-Window 60fps Ambient Backdrop ──

inline WidgetPtr liveDiskBackdrop(bool scanning, double t, const ThemeData& theme) {
    return detail::canvasPainter({
        .painter = [scanning, t, theme](Canvas& c, Size sz) {
            if (sz.width <= 4.0f || sz.height <= 4.0f) return;
            const bool dark = theme.is_dark;
            const Rect full{0.0f, 0.0f, sz.width, sz.height};

            Paint bg;
            bg.setAntiAlias(true);
            bg.setShader(Gradient::linear(
                Point{sz.width * 0.5f, 0.0f}, Point{sz.width * 0.5f, sz.height},
                {Colors::Transparent,
                 theme_colors::withAlpha(theme.accent, dark ? 0.13f : 0.07f),
                 theme_colors::withAlpha(theme.accent, dark ? 0.05f : 0.02f)},
                {0.0f, 0.42f, 1.0f}));
            c.drawRect(full, bg);

            if (scanning) {
                float pulse = 1.0f + 0.10f * std::sin(static_cast<float>(t) * 2.4f);
                Point orb{sz.width * 0.72f, sz.height * 0.34f};
                Paint glow;
                glow.setAntiAlias(true);
                glow.setShader(Gradient::radial(
                    orb, 190.0f * pulse,
                    {theme_colors::withAlpha(theme.accent, dark ? 0.18f : 0.11f), Colors::Transparent},
                    {0.0f, 1.0f}));
                c.drawCircle(orb, 190.0f * pulse, glow);
            }
        },
        .width  = StyleValue::percent(100.0f),
        .height = StyleValue::percent(100.0f),
    });
}

// ── 2. 60fps Interactive Multi-Ring Sunburst Chart ──

inline WidgetPtr sunburstChartCanvas(const std::shared_ptr<FsNode>& root,
                                     const std::vector<SunburstSlice>& slices,
                                     const std::shared_ptr<FsNode>& hovered,
                                     bool scanning, uint64_t live_bytes, uint64_t live_files,
                                     bool apparent, float reveal_p, double t,
                                     const ThemeData& theme, float chart_size = 340.0f) {
    return detail::canvasPainter({
        .painter = [root, slices, hovered, scanning, live_bytes, live_files, apparent, reveal_p, t, theme](Canvas& c, Size sz) {
            const float cx = sz.width * 0.5f;
            const float cy = sz.height * 0.5f;
            const float max_r = std::min(sz.width, sz.height) * 0.46f;
            if (max_r <= 16.0f) return;

            const bool dark = theme.is_dark;
            const float eased = 1.0f - std::pow(1.0f - std::clamp(reveal_p, 0.0f, 1.0f), 3.0f);

            // Subtle base ring tracks
            c.drawCircle(Point{cx, cy}, max_r * 0.51f, makeStroke(dark ? 0x10FFFFFF : 0x0C000000, max_r * 0.28f));
            c.drawCircle(Point{cx, cy}, max_r * 0.795f, makeStroke(dark ? 0x0AFFFFFF : 0x08000000, max_r * 0.21f));

            if (scanning) {
                // 60fps Scanning Radar Sweep
                const float sweep_start = std::fmod(static_cast<float>(t) * 210.0f, 360.0f) - 90.0f;
                const float r_mid = max_r * 0.58f;
                const Rect arc_r{cx - r_mid, cy - r_mid, r_mid * 2.0f, r_mid * 2.0f};
                c.drawArc(arc_r, sweep_start, 115.0f, false,
                          makeStroke(theme_colors::withAlpha(theme.accent, 0.85f), max_r * 0.14f));
                c.drawArc(arc_r, sweep_start + 135.0f, 45.0f, false,
                          makeStroke(theme_colors::withAlpha(theme.accent, 0.35f), max_r * 0.14f));
            } else {
                // Draw Sunburst slices as crisp thick annular arcs
                const float max_deg = 360.0f * eased;
                for (const auto& s : slices) {
                    if (s.start_deg >= max_deg) continue;
                    float vis_sweep = std::min(s.sweep_deg, max_deg - s.start_deg);
                    float gap_deg = (vis_sweep > 2.4f) ? 0.9f : 0.0f;
                    float draw_sweep = std::max(0.5f, vis_sweep - gap_deg);

                    const bool is_hov = (hovered && s.node && hovered->full_path == s.node->full_path);
                    const float pop   = is_hov ? (max_r * 0.035f) : 0.0f;
                    const float r_in  = max_r * s.inner_frac;
                    const float r_out = max_r * s.outer_frac + pop;
                    const float r_mid = (r_in + r_out) * 0.5f;
                    const float stroke_w = std::max(2.0f, r_out - r_in);

                    Paint p;
                    p.setAntiAlias(true);
                    p.setStyle(PaintStyle::Stroke);
                    p.setStrokeWidth(stroke_w);
                    p.setStrokeCap(StrokeCap::Butt);
                    p.setColor(is_hov ? s.color : (hovered ? theme_colors::withAlpha(s.color, 0.55f) : s.color));

                    Rect arc_rect{cx - r_mid, cy - r_mid, r_mid * 2.0f, r_mid * 2.0f};
                    c.drawArc(arc_rect, s.start_deg - 90.0f + gap_deg * 0.5f, draw_sweep, false, p);
                }
            }

            // Center Hub Glass Disc
            const float hub_r = max_r * 0.33f;
            c.drawCircle(Point{cx, cy}, hub_r, makeFill(dark ? 0xCC111622 : 0xEBFFFFFF));
            c.drawCircle(Point{cx, cy}, hub_r, makeStroke(dark ? 0x26FFFFFF : 0x1A000000, 1.2f));

            // Center Hub Typography (Hovered slice OR Current root OR Live scanning progress)
            std::string line1, line2, line3;
            Color accent_c = theme.accent;
            if (scanning) {
                line1 = DiskScanner::formatBytes(live_bytes);
                line2 = DiskScanner::formatCount(live_files) + " " + i18n::tr("files");
                line3 = i18n::tr("Scanning...");
            } else if (hovered && root) {
                uint64_t hb = hovered->displayBytes(apparent);
                uint64_t rb = std::max<uint64_t>(1, root->displayBytes(apparent));
                float pct = (static_cast<float>(hb) / static_cast<float>(rb)) * 100.0f;
                char pbuf[24];
                std::snprintf(pbuf, sizeof(pbuf), "%.1f%%", pct);
                line1 = DiskScanner::formatBytes(hb);
                line2 = hovered->name;
                if (line2.size() > 14) line2 = line2.substr(0, 13) + "…";
                line3 = pbuf;
            } else if (root) {
                line1 = DiskScanner::formatBytes(root->displayBytes(apparent));
                line2 = root->name;
                if (line2.size() > 14) line2 = line2.substr(0, 13) + "…";
                line3 = DiskScanner::formatCount(root->file_count) + " " + i18n::tr("items");
            } else {
                line1 = "—";
                line2 = i18n::tr("Select folder");
            }

            auto drawCentered = [&](const std::string& str, float y, float fsz, Color col, bool bold) {
                if (str.empty()) return;
                float tw = c.measureText(str, fsz, nullptr, bold);
                c.drawText(str, Point{cx - tw * 0.5f, y}, makeFill(col), fsz, nullptr, bold);
            };

            drawCentered(line1, cy - 2.0f, 16.5f, theme.text, true);
            drawCentered(line2, cy + 16.0f, 11.5f, theme.disabled_text, false);
            drawCentered(line3, cy + 31.0f, 10.5f, accent_c, true);
        },
        .width  = StyleValue::point(chart_size),
        .height = StyleValue::point(chart_size),
    });
}

// ── 3. Compact Proportional Usage Bar ──

inline WidgetPtr usageRatioBar(float ratio, Color bar_col, const ThemeData& theme, float h = 6.0f) {
    return detail::canvasPainter({
        .painter = [ratio, bar_col, theme, h](Canvas& c, Size sz) {
            const float y = (sz.height - h) * 0.5f;
            const BorderRadius rad = BorderRadius::circular(h * 0.5f);
            c.drawRRect(Rect{0.0f, y, sz.width, h}, rad,
                        makeFill(theme.is_dark ? 0x1AFFFFFF : 0x14000000));
            float w = std::clamp(ratio, 0.0f, 1.0f) * sz.width;
            if (w > 1.5f) {
                c.drawRRect(Rect{0.0f, y, std::max(h, w), h}, rad, makeFill(bar_col));
            }
        },
        .width  = StyleValue::percent(100.0f),
        .height = StyleValue::point(h + 4.0f),
    });
}

// ── Vector Toolbar & Item Icons ──

inline WidgetPtr sidebarGlyph(Color color, float size = 15.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Rect r{1.5f, 2.5f, sz.width - 3.0f, sz.height - 5.0f};
            c.drawRRect(r, BorderRadius::circular(2.5f), makeStroke(color, 1.35f));
            float sx = r.x + r.width * 0.36f;
            c.drawLine(Point{sx, r.y}, Point{sx, r.bottom()}, makeStroke(color, 1.35f));
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

inline WidgetPtr upArrowGlyph(Color color, float size = 14.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Paint p = makeStroke(color, 1.5f);
            const float cx = sz.width * 0.5f;
            c.drawLine(Point{cx, sz.height * 0.22f}, Point{cx, sz.height * 0.80f}, p);
            Path ah;
            ah.moveTo(sz.width * 0.24f, sz.height * 0.44f);
            ah.lineTo(cx, sz.height * 0.20f);
            ah.lineTo(sz.width * 0.76f, sz.height * 0.44f);
            c.drawPath(ah, p);
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

inline WidgetPtr refreshGlyph(Color color, float size = 14.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Rect r{2.5f, 2.5f, sz.width - 5.0f, sz.height - 5.0f};
            c.drawArc(r, -60.0f, 285.0f, false, makeStroke(color, 1.35f));
            Path ah;
            ah.moveTo(sz.width * 0.72f, sz.height * 0.14f);
            ah.lineTo(sz.width * 0.76f, sz.height * 0.38f);
            ah.lineTo(sz.width * 0.52f, sz.height * 0.34f);
            c.drawPath(ah, makeStroke(color, 1.35f));
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

inline WidgetPtr folderGlyph(Color color, float size = 14.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Path p;
            const float w = sz.width, h = sz.height;
            p.moveTo(w * 0.12f, h * 0.26f);
            p.lineTo(w * 0.40f, h * 0.26f);
            p.lineTo(w * 0.50f, h * 0.38f);
            p.lineTo(w * 0.88f, h * 0.38f);
            p.lineTo(w * 0.88f, h * 0.80f);
            p.lineTo(w * 0.12f, h * 0.80f);
            p.close();
            c.drawPath(p, makeStroke(color, 1.35f));
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

inline WidgetPtr fileGlyph(Color color, float size = 13.0f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Path p;
            const float w = sz.width, h = sz.height;
            p.moveTo(w * 0.22f, h * 0.14f);
            p.lineTo(w * 0.62f, h * 0.14f);
            p.lineTo(w * 0.80f, h * 0.34f);
            p.lineTo(w * 0.80f, h * 0.86f);
            p.lineTo(w * 0.22f, h * 0.86f);
            p.close();
            c.drawPath(p, makeStroke(color, 1.3f));
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

inline WidgetPtr trashGlyph(Color color, float size = 13.5f) {
    return detail::canvasPainter({
        .painter = [color](Canvas& c, Size sz) {
            Paint p = makeStroke(color, 1.3f);
            c.drawLine(Point{sz.width * 0.20f, sz.height * 0.28f}, Point{sz.width * 0.80f, sz.height * 0.28f}, p);
            c.drawLine(Point{sz.width * 0.38f, sz.height * 0.16f}, Point{sz.width * 0.62f, sz.height * 0.16f}, p);
            c.drawRRect(Rect{sz.width * 0.26f, sz.height * 0.28f, sz.width * 0.48f, sz.height * 0.56f},
                        BorderRadius::circular(2.0f), p);
            c.drawLine(Point{sz.width * 0.42f, sz.height * 0.42f}, Point{sz.width * 0.42f, sz.height * 0.72f}, p);
            c.drawLine(Point{sz.width * 0.58f, sz.height * 0.42f}, Point{sz.width * 0.58f, sz.height * 0.72f}, p);
        },
        .width = StyleValue::point(size), .height = StyleValue::point(size),
    });
}

} // namespace vdu::gfx

