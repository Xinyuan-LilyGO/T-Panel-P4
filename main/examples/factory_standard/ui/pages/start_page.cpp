#include "page_common.h"

#define START_PANEL_WIDTH 400
#define START_PANEL_HEIGHT 200
#define START_EXPAND_DELAY_MS 500
#define START_EXPAND_DURATION_MS 800
#define START_HOLD_DURATION_MS 2400
#define START_FADE_OUT_DURATION_MS 600
#define START_DECORATION_OUTSET (6 + 2)

static lv_obj_t *s_start_panel;
static lv_obj_t *s_start_decoration;
static lv_timer_t *s_start_switch_timer;

static void start_page_opa_cb(void *var, int32_t opacity)
{
    lv_obj_set_style_opa(static_cast<lv_obj_t *>(var), static_cast<lv_opa_t>(opacity), 0);
    lv_obj_set_style_opa(s_start_decoration, static_cast<lv_opa_t>(opacity), 0);
}

static void start_page_fade_out_completed_cb(lv_anim_t *anim)
{
    (void)anim;
    ui_page_switch_async(PAGE_HOME);
}

static void start_page_switch_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    s_start_switch_timer = NULL;
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, s_start_panel);
    lv_anim_set_values(&anim, LV_OPA_COVER, LV_OPA_TRANSP);
    lv_anim_set_duration(&anim, START_FADE_OUT_DURATION_MS);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&anim, start_page_opa_cb);
    lv_anim_set_completed_cb(&anim, start_page_fade_out_completed_cb);
    lv_anim_start(&anim);
}

static void start_panel_size_cb(void *var, int32_t width)
{
    const lv_coord_t height = width * START_PANEL_HEIGHT / START_PANEL_WIDTH;
    lv_obj_set_size(static_cast<lv_obj_t *>(var), width, height);
    lv_obj_set_size(s_start_decoration, width + START_DECORATION_OUTSET * 2,
                    height + START_DECORATION_OUTSET * 2);
    start_page_opa_cb(var, width * LV_OPA_COVER / START_PANEL_WIDTH);
}

static void start_panel_expand_completed_cb(lv_anim_t *anim)
{
    (void)anim;
    s_start_switch_timer = lv_timer_create(start_page_switch_timer_cb,
                                           START_HOLD_DURATION_MS, NULL);
    lv_timer_set_repeat_count(s_start_switch_timer, 1);
}

static void start_page_create(Page *page)
{
    lv_obj_set_style_bg_color(page->root, lv_color_hex(CYBER_BG), 0);
    lv_obj_set_style_bg_opa(page->root, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(page->root, 0, 0);
    lv_obj_remove_flag(page->root, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *panel = lv_obj_create(page->root);
    s_start_panel = panel;
    lv_obj_set_size(panel, START_PANEL_WIDTH, START_PANEL_HEIGHT);
    lv_obj_center(panel);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_set_style_radius(panel, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(CYBER_PURPEL), 0);
    lv_obj_set_style_bg_grad_color(panel, lv_color_hex(CYBER_BG), 0);
    lv_obj_set_style_bg_grad_dir(panel, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_main_stop(panel, 0, 0);
    lv_obj_set_style_bg_grad_stop(panel, 255, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(CYBER_PURPEL), 0);
    lv_obj_set_style_border_width(panel, 8, 0);
    lv_obj_set_style_border_side(panel, LV_BORDER_SIDE_FULL, 0);
    lv_obj_remove_flag(panel, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                       LV_OBJ_FLAG_SCROLLABLE));

    // Keep the corners inside a borderless sibling layer, clear of the panel's
    // content insets and clipping. A 2px stroke plus a 6px gap needs 8px per side.
    lv_obj_t *decoration = lv_obj_create(page->root);
    s_start_decoration = decoration;
    lv_obj_remove_style_all(decoration);
    lv_obj_set_size(decoration, START_PANEL_WIDTH + START_DECORATION_OUTSET * 2,
                    START_PANEL_HEIGHT + START_DECORATION_OUTSET * 2);
    lv_obj_center(decoration);
    lv_obj_remove_flag(decoration, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                            LV_OBJ_FLAG_SCROLLABLE));
    page_ui_add_top_left_bottom_right_brackets(
        decoration, START_PANEL_WIDTH + START_DECORATION_OUTSET * 2,
        START_PANEL_HEIGHT + START_DECORATION_OUTSET * 2, CYBER_YELLOW);

    lv_obj_t *logo = page_ui_label(panel, "LILYGO",
                                    &lv_font_ShareTechMono1_50, CYBER_YELLOW_GREEN);
    lv_obj_align(logo, LV_ALIGN_CENTER, 0, -38);

    lv_obj_t *board_name = page_ui_label(panel, "T-Display-P4-Standard",
                                          &lv_font_ShareTechMono1_28, CYBER_MAGENTA);
    lv_obj_align(board_name, LV_ALIGN_CENTER, 0, 48);

    start_panel_size_cb(panel, 0);
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, panel);
    lv_anim_set_values(&anim, 0, START_PANEL_WIDTH);
    lv_anim_set_delay(&anim, START_EXPAND_DELAY_MS);
    lv_anim_set_duration(&anim, START_EXPAND_DURATION_MS);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&anim, start_panel_size_cb);
    lv_anim_set_completed_cb(&anim, start_panel_expand_completed_cb);
    lv_anim_start(&anim);
}

static void start_page_destroy(Page *page)
{
    (void)page;
    if (s_start_panel != NULL)
        lv_anim_delete(s_start_panel, NULL);
    if (s_start_switch_timer != NULL)
    {
        lv_timer_del(s_start_switch_timer);
        s_start_switch_timer = NULL;
    }
    s_start_panel = NULL;
    s_start_decoration = NULL;
}

static void start_page_leave(Page *page)
{
    (void)page;
    (void)ui_page_destroy(PAGE_START);
}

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
