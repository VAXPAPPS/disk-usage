/// @file disk_usage_app.cpp
/// @brief VAXP Disk Usage Analyzer — 60fps Interactive Skia Sunburst Chart, Spring Floating Island Sidebar,
///        Mount Capacity Monitor, Breadcrumb Drill-Down, and Safe FreeDesktop Trash Engine.

#include "ui/disk_usage_app.hpp"
#include "ui/disk_canvas.hpp"
#include "core/disk_scanner.hpp"
#include "core/global_menu_exporter.hpp"
#include "core/i18n.hpp"
#include "core/native_file_dialog.hpp"

#include "enki/animation/ticker.hpp"
#include "enki/app/app.hpp"
#include "enki/app/theme.hpp"
#include "enki/platform/platform.hpp"
#include "enki/rendering/canvas.hpp"
#include "enki/rendering/color.hpp"
#include "enki/rendering/paint.hpp"
#include "enki/widgets/container.hpp"
#include "enki/widgets/flexbox.hpp"
#include "enki/widgets/gesture_detector.hpp"
#include "enki/widgets/scroll_view.hpp"
#include "enki/widgets/stack.hpp"
#include "enki/widgets/text.hpp"
#include "enki/widgets/tooltip.hpp"
#include "enki/widgets/window_frame.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vdu {

using namespace enki;

namespace {

WidgetPtr makeEllipsisText(std::string str, TextStyle style, TextAlign align = TextAlign::Start) {
    auto t = std::make_shared<Text>(std::move(str), std::move(style));
    t->max_lines  = 1;
    t->overflow   = TextOverflow::Ellipsis;
    t->soft_wrap      = false;
    t->text_align     = align;
    t->text_direction = i18n::text_direction();
    return t;
}

TooltipOptions transparentTooltipStyle(const ThemeData& theme) {
    TooltipOptions opts;
    opts.background_color = Colors::Transparent;
    opts.border_color     = Colors::Transparent;
    opts.border_width     = 0.0f;
    opts.elevation        = 0.0f;
    opts.shadow_color     = Colors::Transparent;
    opts.arrow_size       = 0.0f;
    opts.text_color       = theme.text;
    opts.font_size        = 11.5f;
    return opts;
}

WidgetPtr rtlRow(FlexboxProps opts) {
    if (i18n::is_rtl()) {
        std::reverse(opts.children.begin(), opts.children.end());
    }
    return row(std::move(opts));
}

// ── 4-Axis GPU Spring Reveal RenderBox for Floating Island Volumes Sidebar ──

class RenderSidebarSpring : public RenderBox {
public:
    float progress_   = 1.0f;
    float full_width_ = 256.0f;

    RenderSidebarSpring(float p, float fw) : progress_(p), full_width_(fw) {
        applyWidth();
    }

    void update(float p, float fw) {
        if (std::abs(progress_ - p) > 1e-4f || std::abs(full_width_ - fw) > 0.1f) {
            progress_   = p;
            full_width_ = fw;
            applyWidth();
            markNeedsLayout();
            markNeedsPaint();
        }
    }

    bool hitTest(HitTestResult& result, Point localPoint) override {
        if (progress_ < 0.05f) return false;
        return RenderBox::hitTest(result, localPoint);
    }

    bool hitTestChildren(HitTestResult& result, Point localPoint) override {
        if (progress_ < 0.05f) return false;
        return RenderBox::hitTestChildren(result, localPoint);
    }

    void paint(PaintContext& ctx) override {
        if (progress_ <= 0.002f || size_.width <= 0.5f || size_.height <= 0.5f) return;

        const float p     = std::clamp(progress_, 0.0f, 1.08f);
        const float alpha = std::clamp(p * 1.15f, 0.0f, 1.0f);
        const float dx    = (p - 1.0f) * 32.0f;
        const float sc    = 0.93f + 0.07f * p;

        const Rect clip_rect{ctx.offset.x, ctx.offset.y, size_.width + 4.0f, size_.height};
        const float px = ctx.offset.x + full_width_ * 0.5f;
        const float py = ctx.offset.y + size_.height * 0.5f;

        auto& c = ctx.canvas;
        c.save();
        c.clipRect(clip_rect, true);
        if (alpha < 0.995f) c.saveLayerAlpha(alpha, &clip_rect);
        if (std::abs(dx) > 0.05f || std::abs(sc - 1.0f) > 0.001f) {
            c.translate(px + dx, py);
            c.scale(sc, sc);
            c.translate(-px, -py);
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

private:
    void applyWidth() {
        FlexboxStyle st;
        st.width  = StyleValue::point(std::max(0.0f, full_width_ * std::clamp(progress_, 0.0f, 1.0f)));
        st.height = StyleValue::percent(100.0f);
        applyFlexboxStyle(anuNode(), st);
    }
};

class SidebarSpringWidget : public SingleChildRenderObjectWidget {
public:
    float progress;
    float full_width;

    SidebarSpringWidget(float p, float fw, WidgetPtr child)
        : SingleChildRenderObjectWidget(Key::string("vdu_sidebar_spring"), std::move(child)),
          progress(p), full_width(fw) {}

    [[nodiscard]] std::string_view typeName() const override { return "SidebarSpringWidget"; }
    [[nodiscard]] std::unique_ptr<RenderObject> createRenderObject(BuildContext&) override {
        return std::make_unique<RenderSidebarSpring>(progress, full_width);
    }
    void updateRenderObject(BuildContext&, RenderObject& ro) override {
        static_cast<RenderSidebarSpring&>(ro).update(progress, full_width);
    }
};

// ── Main Disk Usage Analyzer Application State ──

class DiskUsageAppState : public State {
public:
    void initState() override {
        State::initState();
        last_tick_ = std::chrono::steady_clock::now();

        volumes_   = DiskScanner::listMountedVolumes();
        quick_loc_ = DiskScanner::quickLocations();
        menu_exporter_.start(currentMenuState());

        locale_slot_ = I18n::onLocaleChanged().connect([this](const Locale&) {
            if (mounted()) {
                setState([] {});
            }
        });

        if (auto* plat = Platform::instance()) {
            key_slot_ = plat->onKeyDown().connect([this](int key, int mods) {
                if (!mounted()) return;
                const bool ctrl = (mods & 2) != 0 || (mods & 4) != 0;
                if (ctrl) {
                    char ch = static_cast<char>(std::tolower(static_cast<unsigned char>(key & 0xFF)));
                    if (ch == 'o') { triggerScanFolderDialog(); return; }
                    if (ch == 'r') { rescanCurrent(); return; }
                    if (ch == 'b') { toggleSidebar(); return; }
                    if (ch == 'q') {
                        if (App::instance()) App::instance()->quit();
                        return;
                    }
                }
                if (key == 0xff1b || key == 256) { // Escape
                    setState([this]() {
                        confirm_perm_delete_ = false;
                        selected_node_.reset();
                    });
                } else if (key == 0xff08 || key == 0x08 || key == 259) { // Backspace = Up one folder
                    navigateUp();
                }
            });
        }

        // Start initial scan (CLI dir or user HOME)
        const auto* w = static_cast<const DiskUsageApp*>(widget());
        std::string start_dir = (w && !w->initial_dir.empty()) ? w->initial_dir : "";
        if (start_dir.empty()) {
            if (const char* h = std::getenv("HOME")) start_dir = h;
            else start_dir = "/";
        }
        startScanAsync(start_dir);

        // 60fps Master Animation Heartbeat (ONLY rebuilds when animating or scanning!)
        frame_cb_ = SchedulerBinding::instance().addFrameCallback([this]() {
            if (!mounted()) return;

            auto now = std::chrono::steady_clock::now();
            float dt = std::chrono::duration<float>(now - last_tick_).count();
            last_tick_ = now;
            dt = std::clamp(dt, 0.001f, 0.05f);

            bool needs_rebuild = false;

            // 1. 4-axis Sidebar spring physics
            const float sb_target = show_sidebar_ ? 1.0f : 0.0f;
            if (std::abs(sb_target - sidebar_pos_) > 0.0008f || std::abs(sidebar_vel_) > 0.002f) {
                const float sb_force = (sb_target - sidebar_pos_) * 340.0f - sidebar_vel_ * 26.5f;
                sidebar_vel_ += sb_force * dt;
                sidebar_pos_ += sidebar_vel_ * dt;
                if (std::abs(sb_target - sidebar_pos_) < 0.0008f && std::abs(sidebar_vel_) < 0.002f) {
                    sidebar_pos_ = sb_target;
                    sidebar_vel_ = 0.0f;
                }
                needs_rebuild = true;
            }

            // 2. Sunburst radial reveal bloom animation
            if (sunburst_reveal_ < 1.0f) {
                sunburst_reveal_ = std::min(1.0f, sunburst_reveal_ + dt * 2.4f);
                needs_rebuild = true;
            }

            // 3. Scanning radar animation (60fps while scan is running)
            if (is_scanning_) {
                needs_rebuild = true;
            }

            // 4. Toast timer
            if (toast_timer_ > 0.0f) {
                toast_timer_ = std::max(0.0f, toast_timer_ - dt);
                if (toast_timer_ <= 0.0f) {
                    toast_msg_.clear();
                    needs_rebuild = true;
                }
            }

            // 5. Window resize tracking
            if (App::instance()) {
                Size wsz = App::instance()->window().getSize();
                if (wsz.width > 200.0f && std::abs(wsz.width - last_win_w_) > 1.0f) {
                    last_win_w_   = wsz.width;
                    needs_rebuild = true;
                }
            }

            // 6. Drain completed background scan or folder-picker path
            std::string picked_dir;
            bool got_scan = false;
            std::shared_ptr<FsNode> completed_tree;
            uint64_t completed_skipped = 0;
            {
                std::lock_guard<std::mutex> lk(async_mu_);
                if (!pending_pick_dir_.empty()) {
                    picked_dir.swap(pending_pick_dir_);
                }
                if (pending_scan_ready_) {
                    completed_tree    = std::move(pending_root_);
                    completed_skipped = pending_skipped_;
                    pending_scan_ready_ = false;
                    got_scan = true;
                }
            }

            if (!picked_dir.empty()) {
                startScanAsync(picked_dir);
                needs_rebuild = true;
            }

            if (got_scan) {
                is_scanning_     = false;
                scan_root_       = completed_tree;
                skipped_dirs_    = completed_skipped;
                nav_stack_.clear();
                if (scan_root_) nav_stack_.push_back(scan_root_);
                hovered_node_.reset();
                selected_node_.reset();
                confirm_perm_delete_ = false;
                rebuildActiveViewData();
                sunburst_reveal_ = 0.0f;
                volumes_         = DiskScanner::listMountedVolumes();
                needs_rebuild    = true;
            }

            processMenuActions();

            if (needs_rebuild) {
                setState([this, dt]() {
                    anim_time_ += static_cast<double>(dt);
                });
            } else {
                anim_time_ += static_cast<double>(dt);
            }
        });
    }

    void dispose() override {
        if (active_progress_) active_progress_->cancel.store(true, std::memory_order_relaxed);
        if (frame_cb_ != 0) {
            SchedulerBinding::instance().removeFrameCallback(frame_cb_);
            frame_cb_ = 0;
        }
        if (auto* plat = Platform::instance()) {
            if (key_slot_ != 0) plat->onKeyDown().disconnect(key_slot_);
        }
        if (locale_slot_ != 0) {
            I18n::onLocaleChanged().disconnect(locale_slot_);
            locale_slot_ = 0;
        }
        menu_exporter_.stop();
        State::dispose();
    }

    WidgetPtr build(BuildContext&) override {
        return themeBuilder([this](BuildContext&, const ThemeData& theme) -> WidgetPtr {
            const bool dark = theme.is_dark;
            const auto cur = currentNode();

            // ── Transparent Sovereign CSD Header (Mathematically Centered, Safe Window Controls) ──
            WidgetPtr leading = container({
                .max_width = 180_px,
                .child = rtlRow({
                    .align_items = Align::Center,
                    .gap = 10.0f,
                    .children = {
                        // Sidebar toggle — intentionally NO tooltip
                        gestureDetector({
                            .child = container({
                                .color = show_sidebar_
                                             ? theme_colors::withAlpha(theme.accent, dark ? 0.22f : 0.14f)
                                             : (dark ? 0x16FFFFFF : 0x0E000000),
                                .border_radius = BorderRadius::circular(8.0f),
                                .align = Alignment::Center,
                                .width = 30_px,
                                .height = 28_px,
                                .child = gfx::sidebarGlyph(show_sidebar_ ? theme.accent : theme.text, 15.0f),
                            }),
                            .on_tap = [this]() { toggleSidebar(); },
                        }),
                        makeEllipsisText(i18n::tr("Disk Usage"), {
                            .color = theme.text,
                            .font_size = 14.0f,
                            .font_weight = FontWeight::Bold,
                        }),
                    },
                }),
            });

            const bool can_up = (nav_stack_.size() > 1);
            WidgetPtr up_btn = gestureDetector({
                .child = tooltip(
                    container({
                        .color = dark ? 0x1AFFFFFF : 0x10000000,
                        .border_radius = BorderRadius::circular(14.0f),
                        .border = Border(dark ? 0x1FFFFFFF : 0x16000000, 1.0f),
                        .align = Alignment::Center,
                        .width = 28_px,
                        .height = 28_px,
                        .child = gfx::upArrowGlyph(can_up ? theme.text : theme.disabled_text, 14.0f),
                    }),
                    i18n::tr("Parent Folder (Backspace)"),
                    transparentTooltipStyle(theme)),
                .on_tap = [this]() { navigateUp(); },
            });

            WidgetPtr size_mode_pill = gestureDetector({
                .child = tooltip(
                    container({
                        .color = apparent_size_
                                     ? theme_colors::withAlpha(theme.accent, dark ? 0.24f : 0.14f)
                                     : (dark ? 0x1AFFFFFF : 0x10000000),
                        .border_radius = BorderRadius::circular(14.0f),
                        .border = Border(apparent_size_ ? theme_colors::withAlpha(theme.accent, 0.45f)
                                                        : (dark ? 0x1FFFFFFF : 0x16000000), 1.0f),
                        .align = Alignment::Center,
                        .height = 28_px,
                        .padding = StyleInsets::symmetric(0.0f, 10.0f),
                        .child = text(apparent_size_ ? i18n::tr("Apparent") : i18n::tr("Allocated"), {
                            .color = apparent_size_ ? theme.accent : theme.text,
                            .font_size = 11.5f,
                            .font_weight = FontWeight::Bold,
                        }),
                    }),
                    i18n::tr("Toggle Allocated vs Apparent Size"),
                    transparentTooltipStyle(theme)),
                .on_tap = [this]() { toggleApparentSize(); },
            });

            WidgetPtr rescan_btn = gestureDetector({
                .child = tooltip(
                    container({
                        .color = dark ? 0x1AFFFFFF : 0x10000000,
                        .border_radius = BorderRadius::circular(14.0f),
                        .border = Border(dark ? 0x1FFFFFFF : 0x16000000, 1.0f),
                        .align = Alignment::Center,
                        .width = 28_px,
                        .height = 28_px,
                        .child = gfx::refreshGlyph(is_scanning_ ? theme.accent : theme.text, 14.0f),
                    }),
                    i18n::tr("Rescan (Ctrl+R)"),
                    transparentTooltipStyle(theme)),
                .on_tap = [this]() { rescanCurrent(); },
            });

            WidgetPtr scan_btn = gestureDetector({
                .child = tooltip(
                    container({
                        .color = theme.accent,
                        .border_radius = BorderRadius::circular(14.0f),
                        .align = Alignment::Center,
                        .height = 28_px,
                        .padding = StyleInsets::symmetric(0.0f, 12.0f),
                        .child = rtlRow({
                            .align_items = Align::Center,
                            .gap = 6.0f,
                            .children = {
                                gfx::folderGlyph(0xFFFFFFFF, 13.0f),
                                text(i18n::tr("Scan Folder"), {
                                    .color = 0xFFFFFFFF,
                                    .font_size = 11.5f,
                                    .font_weight = FontWeight::Bold,
                                }),
                            },
                        }),
                    }),
                    i18n::tr("Choose Folder to Analyze (Ctrl+O)"),
                    transparentTooltipStyle(theme)),
                .on_tap = [this]() { triggerScanFolderDialog(); },
            });

            WidgetPtr controls_cluster = rtlRow({
                .align_items = Align::Center,
                .gap = 8.0f,
                .children = {up_btn, size_mode_pill, rescan_btn, scan_btn},
            });

            float cur_w = last_win_w_;
            if (App::instance()) {
                Size wsz = App::instance()->window().getSize();
                if (wsz.width > 300.0f) cur_w = wsz.width;
            }
            const float avail_w = std::max(280.0f, cur_w - 340.0f);

            auto make_drag_zone = []() -> WidgetPtr {
                GestureDetectorProps gp;
                gp.hit_test_behavior = HitTestBehavior::Opaque;
                gp.child = container(ContainerProps{.height = StyleValue::percent(100.0f)});
                gp.on_tap_down = [](const TapDownDetails& d) {
                    if (App::instance()) {
                        App::instance()->window().beginMove(d.global_position.x, d.global_position.y, 1);
                    }
                };
                gp.on_double_tap = []() {
                    if (App::instance()) {
                        auto& w = App::instance()->window();
                        w.setMaximized(!w.isMaximized());
                    }
                };
                return expanded({.child = std::make_shared<GestureDetector>(gp)});
            };

            WidgetPtr centered_bar = row({
                .align_items = Align::Center,
                .width = StyleValue::point(avail_w),
                .height = StyleValue::percent(100.0f),
                .children = {make_drag_zone(), controls_cluster, make_drag_zone()},
            });

            // ── Full-Window Backdrop + Floating Island Sidebar + Main Workspace ──
            WidgetPtr sidebar_w = std::make_shared<SidebarSpringWidget>(
                sidebar_pos_, 256.0f, buildVolumesSidebar(theme));

            WidgetPtr main_w = expanded({
                .child = buildWorkspace(cur, theme),
            });

            WidgetPtr foreground = rtlRow({
                .width = StyleValue::percent(100.0f),
                .height = StyleValue::percent(100.0f),
                .children = {sidebar_w, main_w},
            });

            WidgetPtr body = Stack{
                .fit = StackFit::Expand,
                .width = StyleValue::percent(100.0f),
                .height = StyleValue::percent(100.0f),
                .children = {
                    gfx::liveDiskBackdrop(is_scanning_, anim_time_, theme),
                    positioned({
                        .child = foreground,
                        .top = 0_px,
                        .right = 0_px,
                        .bottom = 0_px,
                        .left = 0_px,
                    }),
                },
            };

            return windowFrame({
                .window = App::instance() ? &App::instance()->window() : nullptr,
                .content = body,
                .titlebar_leading = leading,
                .titlebar_title_widget = centered_bar,
                .title = i18n::tr("Disk Usage Analyzer"),
                .border_color = dark ? 0x26FFFFFFu : 0x20000000u,
                .background_color = theme.background,
                .titlebar_background_color = Colors::Transparent,
                .titlebar_inactive_background_color = Colors::Transparent,
                .titlebar_height = 46.0f,
                .titlebar_style = TitleBarStyle::Sovereign,
            });
        });
    }

private:
    // ── Floating Island Volumes & Quick Locations Sidebar ──

    WidgetPtr buildVolumesSidebar(const ThemeData& theme) {
        const bool dark = theme.is_dark;
        const Color island_bg = dark ? 0x56101520 : 0xBCFFFFFF;
        const Color island_bd = dark ? 0x1EFFFFFF : 0x1A000000;

        std::vector<WidgetPtr> items;
        items.push_back(text("MOUNTED VOLUMES", {
            .color = theme.disabled_text,
            .font_size = 10.0f,
            .font_weight = FontWeight::Bold,
        }));

        for (const auto& v : volumes_) {
            const bool active = (scan_target_path_ == v.mount_point);
            Color bar_c = theme.accent;
            if (v.used_ratio >= 0.90f)      bar_c = 0xFFEF4444;
            else if (v.used_ratio >= 0.75f) bar_c = 0xFFF59E0B;

            std::string cap = DiskScanner::formatBytes(v.used_bytes) + " / " + DiskScanner::formatBytes(v.total_bytes);

            items.push_back(gestureDetector({
                .child = container({
                    .color = active ? theme_colors::withAlpha(theme.accent, dark ? 0.22f : 0.14f)
                                    : (dark ? 0x0CFFFFFF : 0x08000000),
                    .border_radius = BorderRadius::circular(11.0f),
                    .border = Border(active ? theme_colors::withAlpha(theme.accent, 0.45f) : Colors::Transparent, 1.0f),
                    .width = StyleValue::percent(100.0f),
                    .padding = StyleInsets::symmetric(8.0f, 10.0f),
                    .child = column({
                        .gap = 4.0f,
                        .width = StyleValue::percent(100.0f),
                        .children = {
                            row({
                                .justify_content = Justify::SpaceBetween,
                                .align_items = Align::Center,
                                .width = StyleValue::percent(100.0f),
                                .children = {
                                    expanded({
                                        .child = makeEllipsisText(v.label, {
                                            .color = theme.text,
                                            .font_size = 12.0f,
                                            .font_weight = active ? FontWeight::Bold : FontWeight::Medium,
                                        }),
                                    }),
                                    text(v.fs_type, {.color = theme.disabled_text, .font_size = 10.0f}),
                                },
                            }),
                            gfx::usageRatioBar(v.used_ratio, bar_c, theme, 5.0f),
                            row({
                                .justify_content = Justify::SpaceBetween,
                                .width = StyleValue::percent(100.0f),
                                .children = {
                                    text(cap, {.color = theme.disabled_text, .font_size = 10.0f}),
                                    text(DiskScanner::formatBytes(v.avail_bytes) + " free", {
                                        .color = bar_c,
                                        .font_size = 10.0f,
                                        .font_weight = FontWeight::Bold,
                                    }),
                                },
                            }),
                        },
                    }),
                }),
                .on_tap = [this, mnt = v.mount_point]() { startScanAsync(mnt); },
            }));
        }

        items.push_back(container({
            .padding = StyleInsets::only(6.0f, 0.0f, 0.0f, 0.0f),
            .child = text("QUICK FOLDERS", {
                .color = theme.disabled_text,
                .font_size = 10.0f,
                .font_weight = FontWeight::Bold,
            }),
        }));

        for (const auto& [label, path] : quick_loc_) {
            const bool active = (scan_target_path_ == path);
            items.push_back(gestureDetector({
                .child = container({
                    .color = active ? theme_colors::withAlpha(theme.accent, dark ? 0.22f : 0.14f) : Colors::Transparent,
                    .border_radius = BorderRadius::circular(10.0f),
                    .border = Border(active ? theme_colors::withAlpha(theme.accent, 0.42f) : Colors::Transparent, 1.0f),
                    .width = StyleValue::percent(100.0f),
                    .padding = StyleInsets::only(7.0f, 10.0f, 7.0f, 6.0f),
                    .child = row({
                        .align_items = Align::Center,
                        .gap = 8.0f,
                        .children = {
                            container({
                                .color = active ? theme.accent : Colors::Transparent,
                                .border_radius = BorderRadius::circular(2.0f),
                                .width = 3_px,
                                .height = 18_px,
                            }),
                            gfx::folderGlyph(active ? theme.accent : theme.disabled_text, 13.5f),
                            expanded({
                                .child = makeEllipsisText(label, {
                                    .color = theme.text,
                                    .font_size = 12.5f,
                                    .font_weight = active ? FontWeight::Bold : FontWeight::Medium,
                                }),
                            }),
                        },
                    }),
                }),
                .on_tap = [this, path]() { startScanAsync(path); },
            }));
        }

        return container({
            .width = StyleValue::point(256.0f),
            .height = StyleValue::percent(100.0f),
            .padding = StyleInsets::only(4.0f, 4.0f, 12.0f, 10.0f),
            .child = container({
                .color = island_bg,
                .border_radius = BorderRadius::circular(16.0f),
                .border = Border(island_bd, 1.0f),
                .clip_content = true,
                .width = StyleValue::percent(100.0f),
                .height = StyleValue::percent(100.0f),
                .padding = StyleInsets::only(12.0f, 10.0f, 10.0f, 10.0f),
                .child = scrollView({
                    .child = column({
                        .gap = 6.0f,
                        .width = StyleValue::percent(100.0f),
                        .children = std::move(items),
                    }),
                }),
            }),
        });
    }

    // ── Main Analyzer Workspace (Breadcrumbs + Interactive Sunburst + Breakdown List) ──

    WidgetPtr buildWorkspace(const std::shared_ptr<FsNode>& cur, const ThemeData& theme) {
        const bool dark = theme.is_dark;
        const Color card_bg = dark ? 0x56101520 : 0xBEFFFFFF;
        const Color card_bd = dark ? 0x1EFFFFFF : 0x18000000;

        std::vector<WidgetPtr> col_children;

        // 0. Toast banner
        if (!toast_msg_.empty()) {
            const Color tc = toast_err_ ? 0xFFEF4444u : theme.accent;
            col_children.push_back(container({
                .color = theme_colors::withAlpha(tc, dark ? 0.24f : 0.14f),
                .border_radius = BorderRadius::circular(12.0f),
                .border = Border(theme_colors::withAlpha(tc, 0.48f), 1.0f),
                .width = StyleValue::percent(100.0f),
                .padding = StyleInsets::symmetric(8.0f, 14.0f),
                .child = makeEllipsisText(toast_msg_, {
                    .color = theme.text,
                    .font_size = 12.0f,
                    .font_weight = FontWeight::Medium,
                }),
            }));
        }

        // 1. Breadcrumb Navigation & Summary Bar
        std::vector<WidgetPtr> crumbs;
        for (size_t i = 0; i < nav_stack_.size(); ++i) {
            const bool is_last = (i + 1 == nav_stack_.size());
            if (i > 0) {
                crumbs.push_back(text("›", {.color = theme.disabled_text, .font_size = 12.5f}));
            }
            crumbs.push_back(gestureDetector({
                .child = container({
                    .color = is_last ? theme_colors::withAlpha(theme.accent, dark ? 0.22f : 0.14f)
                                     : (dark ? 0x12FFFFFF : 0x0A000000),
                    .border_radius = BorderRadius::circular(8.0f),
                    .padding = StyleInsets::symmetric(4.0f, 9.0f),
                    .child = text(nav_stack_[i]->name, {
                        .color = is_last ? theme.accent : theme.text,
                        .font_size = 11.5f,
                        .font_weight = is_last ? FontWeight::Bold : FontWeight::Medium,
                    }),
                }),
                .on_tap = [this, i]() { jumpToBreadcrumb(i); },
            }));
        }

        std::string right_meta;
        if (is_scanning_ && active_progress_) {
            right_meta = "Scanning: " + DiskScanner::formatBytes(active_progress_->scanned_bytes.load()) +
                         " (" + DiskScanner::formatCount(active_progress_->scanned_files.load()) + " files)";
        } else if (cur) {
            right_meta = DiskScanner::formatBytes(cur->displayBytes(apparent_size_)) +
                         " • " + DiskScanner::formatCount(cur->file_count) + " files";
            if (skipped_dirs_ > 0) {
                right_meta += " • " + std::to_string(skipped_dirs_) + " restricted skipped";
            }
        }

        col_children.push_back(container({
            .color = card_bg,
            .border_radius = BorderRadius::circular(14.0f),
            .border = Border(card_bd, 1.0f),
            .width = StyleValue::percent(100.0f),
            .padding = StyleInsets::symmetric(8.0f, 14.0f),
            .child = row({
                .justify_content = Justify::SpaceBetween,
                .align_items = Align::Center,
                .gap = 12.0f,
                .width = StyleValue::percent(100.0f),
                .children = {
                    expanded({
                        .child = wrap({
                            .align_items = Align::Center,
                            .gap = 5.0f,
                            .width = StyleValue::percent(100.0f),
                            .children = std::move(crumbs),
                        }),
                    }),
                    text(right_meta, {
                        .color = theme.disabled_text,
                        .font_size = 11.5f,
                        .font_weight = FontWeight::Medium,
                    }),
                },
            }),
        }));

        // 2. Main Split Bento: Left Interactive Sunburst Card + Right Contents Breakdown Card
        const float chart_sz = 336.0f;
        uint64_t live_b = active_progress_ ? active_progress_->scanned_bytes.load() : 0;
        uint64_t live_f = active_progress_ ? active_progress_->scanned_files.load() : 0;

        GestureDetectorProps sb_gp;
        sb_gp.hit_test_behavior = HitTestBehavior::Opaque;
        sb_gp.child = gfx::sunburstChartCanvas(
            cur, active_slices_, hovered_node_, is_scanning_, live_b, live_f,
            apparent_size_, sunburst_reveal_, anim_time_, theme, chart_sz);

        sb_gp.on_hover_move = [this, chart_sz](const PointerEvent& e) {
            if (is_scanning_) return;
            bool hit_center = false;
            auto hit = gfx::hitTestSunburst(e.localPosition, Size{chart_sz, chart_sz}, active_slices_, hit_center);
            const std::string prev_p = hovered_node_ ? hovered_node_->full_path : "";
            const std::string next_p = hit ? hit->full_path : "";
            if (prev_p != next_p) {
                setState([this, hit]() { hovered_node_ = hit; });
            }
        };
        sb_gp.on_hover_exit = [this](const PointerEvent&) {
            if (hovered_node_) {
                setState([this]() { hovered_node_.reset(); });
            }
        };
        sb_gp.on_tap_down = [this, chart_sz](const TapDownDetails& d) {
            if (is_scanning_) return;
            bool hit_center = false;
            auto hit = gfx::hitTestSunburst(d.local_position, Size{chart_sz, chart_sz}, active_slices_, hit_center);
            if (hit_center) {
                navigateUp();
            } else if (hit) {
                if (hit->is_dir && !hit->children.empty()) {
                    drillInto(hit);
                } else {
                    setState([this, hit]() {
                        selected_node_       = hit;
                        confirm_perm_delete_ = false;
                    });
                }
            }
        };

        WidgetPtr sunburst_card = container({
            .color = card_bg,
            .border_radius = BorderRadius::circular(16.0f),
            .border = Border(card_bd, 1.0f),
            .width = StyleValue::point(376.0f),
            .height = StyleValue::percent(100.0f),
            .padding = StyleInsets::symmetric(14.0f, 16.0f),
            .child = column({
                .align_items = Align::Center,
                .gap = 10.0f,
                .width = StyleValue::percent(100.0f),
                .height = StyleValue::percent(100.0f),
                .children = {
                    row({
                        .justify_content = Justify::SpaceBetween,
                        .align_items = Align::Center,
                        .width = StyleValue::percent(100.0f),
                        .children = {
                            text("STORAGE RING", {.color = theme.disabled_text, .font_size = 10.5f, .font_weight = FontWeight::Bold}),
                            text(can_up_hint(), {.color = theme.disabled_text, .font_size = 10.5f}),
                        },
                    }),
                    expanded({
                        .child = container({
                            .align = Alignment::Center,
                            .width = StyleValue::percent(100.0f),
                            .height = StyleValue::percent(100.0f),
                            .child = std::make_shared<GestureDetector>(sb_gp),
                        }),
                    }),
                    makeEllipsisText(cur ? cur->full_path : scan_target_path_, {
                        .color = theme.disabled_text,
                        .font_size = 10.5f,
                        .font_family = "monospace",
                    }),
                },
            }),
        });

        WidgetPtr list_card = expanded({
            .child = buildBreakdownListCard(cur, theme, card_bg, card_bd),
        });

        col_children.push_back(expanded({
            .child = rtlRow({
                .gap = 12.0f,
                .width = StyleValue::percent(100.0f),
                .height = StyleValue::percent(100.0f),
                .children = {sunburst_card, list_card},
            }),
        }));

        return container({
            .width = StyleValue::percent(100.0f),
            .height = StyleValue::percent(100.0f),
            .padding = StyleInsets::only(4.0f, 14.0f, 12.0f, 10.0f),
            .child = column({
                .gap = 10.0f,
                .width = StyleValue::percent(100.0f),
                .height = StyleValue::percent(100.0f),
                .children = std::move(col_children),
            }),
        });
    }

    WidgetPtr buildBreakdownListCard(const std::shared_ptr<FsNode>& cur,
                                     const ThemeData& theme, Color card_bg, Color card_bd) {
        const bool dark = theme.is_dark;
        std::vector<WidgetPtr> rows;

        const uint64_t total_b = (cur && cur->displayBytes(apparent_size_) > 0)
                                     ? cur->displayBytes(apparent_size_)
                                     : 1ULL;

        if (cur && !is_scanning_) {
            const size_t max_show = std::min<size_t>(sorted_children_.size(), 160);
            rows.reserve(max_show);

            for (size_t i = 0; i < max_show; ++i) {
                const auto& child = sorted_children_[i];
                const uint64_t cb = child->displayBytes(apparent_size_);
                const float ratio = std::clamp(static_cast<float>(cb) / static_cast<float>(total_b), 0.0f, 1.0f);
                const Color col   = gfx::sliceColor(i);
                const bool is_sel = (selected_node_ && selected_node_->full_path == child->full_path);
                const bool is_hov = (hovered_node_ && hovered_node_->full_path == child->full_path);

                char pct_buf[20];
                std::snprintf(pct_buf, sizeof(pct_buf), "%.1f%%", ratio * 100.0f);

                std::string sub = child->is_dir
                                      ? (DiskScanner::formatCount(child->file_count) + " files" +
                                         (child->unreadable ? " • restricted" : ""))
                                      : "File";

                GestureDetectorProps rgp;
                rgp.on_tap = [this, child]() {
                    setState([this, child]() {
                        selected_node_       = child;
                        confirm_perm_delete_ = false;
                    });
                };
                rgp.on_double_tap = [this, child]() {
                    if (child->is_dir && !child->children.empty()) {
                        drillInto(child);
                    }
                };
                rgp.on_hover_enter = [this, child](const PointerEvent&) {
                    if (!hovered_node_ || hovered_node_->full_path != child->full_path) {
                        setState([this, child]() { hovered_node_ = child; });
                    }
                };
                rgp.child = container({
                    .color = (is_sel || is_hov)
                                 ? theme_colors::withAlpha(theme.accent, dark ? 0.20f : 0.12f)
                                 : (i % 2 == 0 ? Colors::Transparent : (dark ? 0x08FFFFFF : 0x05000000)),
                    .border_radius = BorderRadius::circular(10.0f),
                    .border = Border(is_sel ? theme_colors::withAlpha(theme.accent, 0.45f) : Colors::Transparent, 1.0f),
                    .width = StyleValue::percent(100.0f),
                    .padding = StyleInsets::symmetric(7.0f, 10.0f),
                    .child = row({
                        .align_items = Align::Center,
                        .gap = 10.0f,
                        .width = StyleValue::percent(100.0f),
                        .children = {
                            container({
                                .color = col,
                                .border_radius = BorderRadius::circular(4.0f),
                                .width = 8_px,
                                .height = 24_px,
                            }),
                            child->is_dir ? gfx::folderGlyph(col, 14.0f) : gfx::fileGlyph(theme.disabled_text, 13.0f),
                            expanded({
                                .child = column({
                                    .gap = 2.0f,
                                    .children = {
                                        makeEllipsisText(child->name, {
                                            .color = theme.text,
                                            .font_size = 12.5f,
                                            .font_weight = child->is_dir ? FontWeight::Bold : FontWeight::Normal,
                                        }),
                                        makeEllipsisText(sub, {
                                            .color = theme.disabled_text,
                                            .font_size = 10.5f,
                                        }),
                                    },
                                }),
                            }),
                            container({
                                .width = 86_px,
                                .child = gfx::usageRatioBar(ratio, col, theme, 5.0f),
                            }),
                            container({
                                .align = Alignment::CenterRight,
                                .width = 76_px,
                                .child = column({
                                    .align_items = Align::End,
                                    .gap = 1.0f,
                                    .children = {
                                        text(DiskScanner::formatBytes(cb), {
                                            .color = theme.text,
                                            .font_size = 12.0f,
                                            .font_weight = FontWeight::Bold,
                                        }),
                                        text(pct_buf, {
                                            .color = theme.disabled_text,
                                            .font_size = 10.0f,
                                        }),
                                    },
                                }),
                            }),
                        },
                    }),
                });
                rows.push_back(std::make_shared<GestureDetector>(rgp));
            }
        }

        if (rows.empty()) {
            rows.push_back(container({
                .align = Alignment::Center,
                .width = StyleValue::percent(100.0f),
                .padding = StyleInsets::symmetric(48.0f, 12.0f),
                .child = text(is_scanning_ ? "Analyzing directory tree..." : "Folder is empty", {
                    .color = theme.disabled_text,
                    .font_size = 13.0f,
                }),
            }));
        }

        auto sortPill = [&](const std::string& lbl, int mode) -> WidgetPtr {
            const bool active = (sort_mode_ == mode);
            return gestureDetector({
                .child = container({
                    .color = active ? theme_colors::withAlpha(theme.accent, dark ? 0.24f : 0.14f)
                                    : (dark ? 0x12FFFFFF : 0x0A000000),
                    .border_radius = BorderRadius::circular(7.0f),
                    .padding = StyleInsets::symmetric(3.0f, 8.0f),
                    .child = text(lbl, {
                        .color = active ? theme.accent : theme.disabled_text,
                        .font_size = 10.5f,
                        .font_weight = active ? FontWeight::Bold : FontWeight::Medium,
                    }),
                }),
                .on_tap = [this, mode]() {
                    setState([this, mode]() {
                        sort_mode_ = mode;
                        rebuildActiveViewData();
                    });
                },
            });
        };

        std::vector<WidgetPtr> card_kids;
        card_kids.push_back(rtlRow({
            .justify_content = Justify::SpaceBetween,
            .align_items = Align::Center,
            .width = StyleValue::percent(100.0f),
            .children = {
                text(i18n::tr("CONTENTS (DOUBLE-CLICK TO OPEN)"), {
                    .color = theme.disabled_text,
                    .font_size = 10.0f,
                    .font_weight = FontWeight::Bold,
                }),
                rtlRow({
                    .gap = 5.0f,
                    .children = {sortPill(i18n::tr("Size"), 0), sortPill(i18n::tr("Files"), 1), sortPill(i18n::tr("Name"), 2)},
                }),
            },
        }));

        card_kids.push_back(expanded({
            .child = scrollView({
                .child = column({
                    .gap = 2.0f,
                    .width = StyleValue::percent(100.0f),
                    .children = std::move(rows),
                }),
            }),
        }));

        // Selected item action footer (Open / Trash / Delete)
        if (selected_node_) {
            const bool protected_p = DiskScanner::isProtectedPath(selected_node_->full_path);
            std::vector<WidgetPtr> btns;

            if (selected_node_->is_dir && !selected_node_->children.empty()) {
                btns.push_back(gestureDetector({
                    .child = container({
                        .color = theme_colors::withAlpha(theme.accent, dark ? 0.24f : 0.16f),
                        .border_radius = BorderRadius::circular(8.0f),
                        .padding = StyleInsets::symmetric(5.0f, 10.0f),
                        .child = text(i18n::tr("Inspect"), {.color = theme.accent, .font_size = 11.5f, .font_weight = FontWeight::Bold}),
                    }),
                    .on_tap = [this, n = selected_node_]() { drillInto(n); },
                }));
            }

            btns.push_back(gestureDetector({
                .child = container({
                    .color = dark ? 0x1AFFFFFF : 0x10000000,
                    .border_radius = BorderRadius::circular(8.0f),
                    .padding = StyleInsets::symmetric(5.0f, 10.0f),
                    .child = text(i18n::tr("Show in Files"), {.color = theme.text, .font_size = 11.5f}),
                }),
                .on_tap = [p = selected_node_->full_path]() { DiskScanner::openInFileManager(p); },
            }));

            if (!protected_p) {
                if (confirm_perm_delete_) {
                    btns.push_back(gestureDetector({
                        .child = container({
                            .color = 0xFFEF4444,
                            .border_radius = BorderRadius::circular(8.0f),
                            .padding = StyleInsets::symmetric(5.0f, 10.0f),
                            .child = text(i18n::tr("Confirm Delete"), {.color = 0xFFFFFFFF, .font_size = 11.5f, .font_weight = FontWeight::Bold}),
                        }),
                        .on_tap = [this, p = selected_node_->full_path]() { performDelete(p, true); },
                    }));
                    btns.push_back(gestureDetector({
                        .child = container({
                            .color = dark ? 0x18FFFFFF : 0x0E000000,
                            .border_radius = BorderRadius::circular(8.0f),
                            .padding = StyleInsets::symmetric(5.0f, 8.0f),
                            .child = text(i18n::tr("Cancel"), {.color = theme.text, .font_size = 11.5f}),
                        }),
                        .on_tap = [this]() { setState([this]() { confirm_perm_delete_ = false; }); },
                    }));
                } else {
                    btns.push_back(gestureDetector({
                        .child = container({
                            .color = theme_colors::withAlpha(0xFFF59E0B, dark ? 0.22f : 0.14f),
                            .border_radius = BorderRadius::circular(8.0f),
                            .padding = StyleInsets::symmetric(5.0f, 10.0f),
                            .child = text("Move to Trash", {.color = 0xFFF59E0B, .font_size = 11.5f, .font_weight = FontWeight::Bold}),
                        }),
                        .on_tap = [this, p = selected_node_->full_path]() { performDelete(p, false); },
                    }));
                    btns.push_back(gestureDetector({
                        .child = container({
                            .color = theme_colors::withAlpha(0xFFEF4444, dark ? 0.20f : 0.12f),
                            .border_radius = BorderRadius::circular(8.0f),
                            .padding = StyleInsets::symmetric(5.0f, 8.0f),
                            .child = gfx::trashGlyph(0xFFEF4444, 13.0f),
                        }),
                        .on_tap = [this]() { setState([this]() { confirm_perm_delete_ = true; }); },
                    }));
                }
            }

            card_kids.push_back(container({
                .color = dark ? 0x14FFFFFF : 0x0A000000,
                .border_radius = BorderRadius::circular(11.0f),
                .width = StyleValue::percent(100.0f),
                .padding = StyleInsets::symmetric(7.0f, 10.0f),
                .child = row({
                    .justify_content = Justify::SpaceBetween,
                    .align_items = Align::Center,
                    .gap = 8.0f,
                    .width = StyleValue::percent(100.0f),
                    .children = {
                        expanded({
                            .child = makeEllipsisText(selected_node_->name, {
                                .color = theme.text,
                                .font_size = 12.0f,
                                .font_weight = FontWeight::Bold,
                            }),
                        }),
                        row({
                            .align_items = Align::Center,
                            .gap = 6.0f,
                            .children = std::move(btns),
                        }),
                    },
                }),
            }));
        }

        return container({
            .color = card_bg,
            .border_radius = BorderRadius::circular(16.0f),
            .border = Border(card_bd, 1.0f),
            .clip_content = true,
            .width = StyleValue::percent(100.0f),
            .height = StyleValue::percent(100.0f),
            .padding = StyleInsets::symmetric(12.0f, 14.0f),
            .child = column({
                .gap = 8.0f,
                .width = StyleValue::percent(100.0f),
                .height = StyleValue::percent(100.0f),
                .children = std::move(card_kids),
            }),
        });
    }

    // ── State & Scan Helpers ──

    std::shared_ptr<FsNode> currentNode() const {
        return nav_stack_.empty() ? nullptr : nav_stack_.back();
    }

    const char* can_up_hint() const {
        return (nav_stack_.size() > 1) ? "Click center to go up" : "Click ring to drill down";
    }

    GlobalMenuState currentMenuState() const {
        GlobalMenuState s;
        s.show_sidebar  = show_sidebar_;
        s.apparent_size = apparent_size_;
        s.theme_mode    = theme_mode_;
        return s;
    }

    void rebuildActiveViewData() {
        auto cur = currentNode();
        active_slices_ = gfx::buildSunburstLayout(cur, apparent_size_);
        sorted_children_.clear();
        if (!cur) return;
        sorted_children_ = cur->children;
        std::sort(sorted_children_.begin(), sorted_children_.end(),
                  [this](const std::shared_ptr<FsNode>& a, const std::shared_ptr<FsNode>& b) {
                      if (sort_mode_ == 1) {
                          if (a->file_count != b->file_count) return a->file_count > b->file_count;
                      } else if (sort_mode_ == 2) {
                          return a->name < b->name;
                      }
                      uint64_t ab = a->displayBytes(apparent_size_);
                      uint64_t bb = b->displayBytes(apparent_size_);
                      if (ab != bb) return ab > bb;
                      return a->name < b->name;
                  });
    }

    void drillInto(const std::shared_ptr<FsNode>& node) {
        if (!node || !node->is_dir) return;
        setState([this, node]() {
            nav_stack_.push_back(node);
            hovered_node_.reset();
            selected_node_.reset();
            confirm_perm_delete_ = false;
            sunburst_reveal_     = 0.0f;
            rebuildActiveViewData();
        });
    }

    void navigateUp() {
        if (nav_stack_.size() <= 1) return;
        setState([this]() {
            nav_stack_.pop_back();
            hovered_node_.reset();
            selected_node_.reset();
            confirm_perm_delete_ = false;
            sunburst_reveal_     = 0.0f;
            rebuildActiveViewData();
        });
    }

    void jumpToBreadcrumb(size_t idx) {
        if (idx + 1 >= nav_stack_.size()) return;
        setState([this, idx]() {
            nav_stack_.resize(idx + 1);
            hovered_node_.reset();
            selected_node_.reset();
            confirm_perm_delete_ = false;
            sunburst_reveal_     = 0.0f;
            rebuildActiveViewData();
        });
    }

    void startScanAsync(const std::string& path) {
        if (path.empty()) return;
        if (active_progress_) active_progress_->cancel.store(true, std::memory_order_relaxed);

        auto prog = std::make_shared<ScanProgress>();
        active_progress_  = prog;
        scan_target_path_ = path;
        const uint64_t job_id = ++scan_job_seq_;

        setState([this]() {
            is_scanning_         = true;
            hovered_node_.reset();
            selected_node_.reset();
            confirm_perm_delete_ = false;
        });

        std::thread([this, path, prog, job_id]() {
            auto tree = DiskScanner::scanDirectory(path, *prog, true);
            if (prog->cancel.load(std::memory_order_relaxed) || job_id != scan_job_seq_.load()) {
                return;
            }
            std::lock_guard<std::mutex> lk(async_mu_);
            pending_root_       = std::move(tree);
            pending_skipped_    = prog->skipped_dirs.load();
            pending_scan_ready_ = true;
        }).detach();
    }

    void rescanCurrent() {
        if (!scan_target_path_.empty()) startScanAsync(scan_target_path_);
    }

    void triggerScanFolderDialog() {
        openFolderDialog([this](std::string dir) {
            if (!dir.empty()) {
                std::lock_guard<std::mutex> lk(async_mu_);
                pending_pick_dir_ = std::move(dir);
            }
        });
    }

    void performDelete(const std::string& path, bool permanent) {
        TrashResult r = permanent ? DiskScanner::deletePermanently(path)
                                  : DiskScanner::moveToTrash(path);
        setState([this, r]() {
            toast_msg_           = r.message;
            toast_err_           = !r.ok;
            toast_timer_         = 4.5f;
            confirm_perm_delete_ = false;
            selected_node_.reset();
        });
        if (r.ok) {
            rescanCurrent();
        }
    }

    void toggleSidebar() {
        setState([this]() { show_sidebar_ = !show_sidebar_; });
        menu_exporter_.sync_state(currentMenuState());
    }

    void toggleApparentSize() {
        setState([this]() {
            apparent_size_   = !apparent_size_;
            sunburst_reveal_ = 0.0f;
            rebuildActiveViewData();
        });
        menu_exporter_.sync_state(currentMenuState());
    }

    void processMenuActions() {
        auto actions = menu_exporter_.take_pending_actions();
        for (auto act : actions) {
            switch (act) {
                case GlobalMenuAction::ScanFolder:         triggerScanFolderDialog(); break;
                case GlobalMenuAction::RescanCurrent:      rescanCurrent(); break;
                case GlobalMenuAction::QuitApp:
                    if (App::instance()) App::instance()->quit();
                    break;
                case GlobalMenuAction::ToggleSidebar:      toggleSidebar(); break;
                case GlobalMenuAction::ToggleApparentSize: toggleApparentSize(); break;
                case GlobalMenuAction::ThemeSystem:
                    theme_mode_ = 0;
                    ThemeManager::setMode(ThemeMode::System);
                    menu_exporter_.sync_state(currentMenuState());
                    break;
                case GlobalMenuAction::ThemeLight:
                    theme_mode_ = 1;
                    ThemeManager::setMode(ThemeMode::Light);
                    menu_exporter_.sync_state(currentMenuState());
                    break;
                case GlobalMenuAction::ThemeDark:
                    theme_mode_ = 2;
                    ThemeManager::setMode(ThemeMode::Dark);
                    menu_exporter_.sync_state(currentMenuState());
                    break;
                case GlobalMenuAction::ThemeLive:
                    theme_mode_ = 3;
                    ThemeManager::setMode(ThemeMode::Live);
                    menu_exporter_.sync_state(currentMenuState());
                    break;
                default: break;
            }
        }
    }

    // ── State Members ──
    std::chrono::steady_clock::time_point last_tick_{};
    double anim_time_ = 0.0;
    SlotId key_slot_    = 0;
    SlotId locale_slot_ = 0;
    size_t frame_cb_  = 0;
    float  last_win_w_ = 1140.0f;

    // Sidebar & Sunburst animations
    bool  show_sidebar_    = true;
    float sidebar_pos_     = 1.0f;
    float sidebar_vel_     = 0.0f;
    float sunburst_reveal_ = 0.0f;

    // Volumes & scan tree
    std::vector<MountVolume> volumes_;
    std::vector<std::pair<std::string, std::string>> quick_loc_;
    std::string scan_target_path_;
    std::shared_ptr<FsNode> scan_root_;
    std::vector<std::shared_ptr<FsNode>> nav_stack_;
    std::vector<gfx::SunburstSlice>      active_slices_;
    std::vector<std::shared_ptr<FsNode>> sorted_children_;
    std::shared_ptr<FsNode> hovered_node_;
    std::shared_ptr<FsNode> selected_node_;

    bool     is_scanning_         = true;
    bool     apparent_size_       = false;
    bool     confirm_perm_delete_ = false;
    int      sort_mode_           = 0; // 0: Size, 1: Files, 2: Name
    int      theme_mode_          = 0;
    uint64_t skipped_dirs_        = 0;

    // Toast
    std::string toast_msg_;
    bool        toast_err_   = false;
    float       toast_timer_ = 0.0f;

    // Async scan marshaling
    std::atomic<uint64_t> scan_job_seq_{0};
    std::shared_ptr<ScanProgress> active_progress_;
    std::mutex async_mu_;
    bool pending_scan_ready_ = false;
    std::shared_ptr<FsNode> pending_root_;
    uint64_t pending_skipped_ = 0;
    std::string pending_pick_dir_;

    GlobalMenuExporter menu_exporter_;
};

} // namespace

std::unique_ptr<State> DiskUsageApp::createState() {
    return std::make_unique<DiskUsageAppState>();
}

} // namespace vdu
