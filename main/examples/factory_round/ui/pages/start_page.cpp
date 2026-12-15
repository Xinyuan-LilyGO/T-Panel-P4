#include "page_common.h"

namespace
{
constexpr int32_t kRingSize = 376;
constexpr auto kPassiveFlags = static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
constexpr int32_t kSweepMs = 1280;
constexpr int32_t kHoldMs = 720;
constexpr int32_t kFadeMs = 400;
constexpr int32_t kDurationMs = kSweepMs + kHoldMs + kFadeMs;

struct StartView
{
    lv_obj_t *ring;
    lv_obj_t *logo;
    lv_obj_t *model;
    lv_obj_t *dot;
};

StartView s_view{};

int32_t ease(int32_t elapsed, int32_t duration)
{
    if (elapsed <= 0) return 0;
    if (elapsed >= duration) return LV_OPA_COVER;

    const int32_t t = elapsed * 255 / duration;
    return t * t * (3 * 255 - 2 * t) / (255 * 255);
}

void start_frame(void *var, int32_t ms)
{
    auto &view = *static_cast<StartView *>(var);
    const int32_t fade = ease(kDurationMs - ms, kFadeMs);
    const int32_t logo = ease(ms, 620);
    const int32_t model = ease(ms - 220, 540);
    lv_obj_set_y(view.logo, -19 + 10 * (255 - logo) / 255);
    lv_obj_set_style_text_opa(view.logo, logo * fade / 255, 0);
    lv_obj_set_style_text_opa(view.model, model * fade / 255 * LV_OPA_80 / 255, 0);

    // Sweep from six o'clock in both directions, leaving a gap at the top.
    const int32_t half = 174 * ease(ms, kSweepMs) / 255;
    lv_arc_set_angles(view.ring, 180 - half, 180 + half);
    lv_obj_set_style_arc_opa(view.ring, fade * LV_OPA_50 / 255, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(view.dot, ease(ms - kSweepMs + 280, 280) * fade / 255, 0);
}

void start_page_create(Page *page)
{
    auto *root = page->root;
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    page_ui_apply_background(root);

    auto *ring = s_view.ring = lv_arc_create(root);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, kRingSize, kRingSize);
    lv_obj_center(ring);
    lv_obj_remove_flag(ring, kPassiveFlags);
    lv_arc_set_rotation(ring, 270);
    lv_obj_set_style_arc_opa(ring, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_color(ring, lv_color_hex(BG_COLOR_MINT), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(ring, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(ring, true, LV_PART_INDICATOR);

    auto *dot = s_view.dot = lv_obj_create(root);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 10, 10);
    lv_obj_align(dot, LV_ALIGN_CENTER, 0, 2 - kRingSize / 2);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(BG_COLOR_MINT), 0);
    lv_obj_remove_flag(dot, kPassiveFlags);

    s_view.logo = page_ui_label(root, "LILYGO", &lv_font_Inter_18pt_ExtraBold_64, BG_COLOR_WHITE);
    lv_obj_center(s_view.logo);
    s_view.model = page_ui_label(root, "T-Display-P4-Round", &lv_font_Inter_18pt_Regular_24,
                                 BG_COLOR_WHITE);
    lv_obj_align(s_view.model, LV_ALIGN_CENTER, 0, 38);

    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, &s_view);
    lv_anim_set_values(&anim, 0, kDurationMs);
    lv_anim_set_duration(&anim, kDurationMs);
    lv_anim_set_exec_cb(&anim, start_frame);
    lv_anim_set_completed_cb(&anim, [](lv_anim_t *) { ui_page_switch_async(PAGE_HOME); });
    if (!lv_anim_start(&anim))
        ui_page_switch_async(PAGE_HOME);
}

void start_page_destroy(Page *)
{
    lv_anim_delete(&s_view, start_frame);
    s_view = {};
}

static void start_page_leave(Page *page)
{
    (void)page;
    (void)ui_page_destroy(PAGE_START);
}
} // namespace

extern "C" void start_page_register(void)
{
    Page page{};
    page.id = PAGE_START;
    page.name = "start";
    page.on_create = start_page_create;
    page.on_destroy = start_page_destroy;
    page.on_leave = start_page_leave;
    ui_page_register(&page);
}
