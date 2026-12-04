#include "page_common.h"

#include <ui/assets/image/app_icons.h>
#include <ui/core/status_bar.h>
#include <string.h>

extern "C" {
extern const lv_image_dsc_t _jijiawaiqiebiankuang_RGB565A8_720x720;
extern const lv_image_dsc_t _bot_left_checker_RGB565A8_110x32;
extern const lv_image_dsc_t _bot_right_stripes_RGB565A8_120x32;
}

typedef struct
{
    const char *name;
    const lv_image_dsc_t *icon;
    PageType page;
} home_app_t;

typedef struct
{
    lv_obj_t *root;
    lv_obj_t *apps;
    lv_obj_t *frame;
    lv_opa_t frame_opa;
    lv_obj_t *status_bar;
    lv_obj_t *logo;
    lv_timer_t *logo_gradient_timer;
    uint16_t logo_gradient_phase;
} home_page_ui_t;

#define HOME_STATUS_ANIM_DURATION_MS 700
#define HOME_STATUS_START_Y (-48)
#define HOME_FRAME_ANIM_DURATION_MS 240
#define HOME_LOGO_ANIM_DURATION_MS 850
#define HOME_LOGO_START_Y 96
#define HOME_APP_CARD_WIDTH 184
#define HOME_APP_CARD_HEIGHT 250
#define HOME_APP_GRID_X 68
#define HOME_APP_GRID_Y 103
#define HOME_APP_GRID_GAP_X 12
#define HOME_APP_GRID_GAP_Y 20
#define HOME_APP_GRID_COLUMNS 3
#define HOME_APP_GRID_VISIBLE_ROWS 2
#define HOME_APP_GRID_WIDTH \
    (HOME_APP_GRID_COLUMNS * HOME_APP_CARD_WIDTH + (HOME_APP_GRID_COLUMNS - 1) * HOME_APP_GRID_GAP_X)
#define HOME_APP_GRID_HEIGHT \
    (HOME_APP_GRID_VISIBLE_ROWS * HOME_APP_CARD_HEIGHT + (HOME_APP_GRID_VISIBLE_ROWS - 1) * HOME_APP_GRID_GAP_Y)

static home_page_ui_t s_home_ui;
static bool s_home_status_animation_started;
// Keep navigation position independently of the LVGL objects recreated on return.
static int32_t s_home_apps_scroll_y;

static void home_logo_gradient_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (s_home_ui.logo == NULL)
        return;

    constexpr uint32_t colors[] = {CYBER_YELLOW_GREEN, CYBER_CYAN, CYBER_MAGENTA};
    constexpr uint16_t segment_size = 256U;
    constexpr uint16_t cycle_size = segment_size * 3U;
    const uint16_t phase = s_home_ui.logo_gradient_phase;
    const uint8_t segment = static_cast<uint8_t>(phase / segment_size);
    const uint8_t fraction = static_cast<uint8_t>(phase % segment_size);
    const uint8_t next_next = static_cast<uint8_t>((segment + 2U) % 3U);

    const lv_color_t text = lv_color_mix(
        lv_color_hex(colors[segment]), lv_color_hex(colors[next_next]), fraction);
    /* Keep the animated color treatment on the lettering only. */
    lv_obj_set_style_text_color(s_home_ui.logo, text, 0);
    s_home_ui.logo_gradient_phase =
        static_cast<uint16_t>((phase + 4U) % cycle_size);
}

static const home_app_t s_home_apps[] = {
    {"Music", &_icons8_music_80_RGB565A8_80x80, PAGE_MUSIC},
    {"Record", &_icons8_record_80_RGB565A8_80x80, PAGE_RECORD},
    {"Camera", &_icons8_camera_80_RGB565A8_80x80, PAGE_CAMERA},
    {"Lora", &_icons8_lora_80_RGB565A8_80x80, PAGE_LORA},
    {"Weather", &_icons8_weather_80_RGB565A8_80x80, PAGE_WEATHER},
    {"BLE Radar", &dottedd_radar_80, PAGE_BLE_RADAR},
    {"Calculator", &_icons8_calculator_80_RGB565A8_80x80, PAGE_CALCULATOR},
    {"File", &_icons8_files_80_RGB565A8_80x80, PAGE_FILE},
    {"Set", &_icons8_set_80_RGB565A8_80x80, PAGE_SET},
};

static void home_app_clicked_cb(lv_event_t *event)
{
    const home_app_t *app = static_cast<const home_app_t *>(lv_event_get_user_data(event));
    if (app != NULL)
    {
        ui_page_switch_async(app->page);
    }
}

static void home_translate_y_cb(void *var, int32_t value)
{
    lv_obj_set_style_translate_y(static_cast<lv_obj_t *>(var), value, 0);
}

static void home_app_create(lv_obj_t *parent, const home_app_t *app, int index)
{
    lv_obj_t *tile = lv_obj_create(parent);
    const int column = index % HOME_APP_GRID_COLUMNS;
    const int row = index / HOME_APP_GRID_COLUMNS;
    lv_obj_set_size(tile, HOME_APP_CARD_WIDTH, HOME_APP_CARD_HEIGHT);
    lv_obj_set_pos(tile,
                   column * (HOME_APP_CARD_WIDTH + HOME_APP_GRID_GAP_X),
                   row * (HOME_APP_CARD_HEIGHT + HOME_APP_GRID_GAP_Y));
    lv_obj_set_style_bg_color(tile, lv_color_hex(CYBER_PURPEL), 0);
    lv_obj_set_style_bg_opa(tile, 113, 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_60, LV_STATE_PRESSED);
    lv_obj_set_style_bg_grad_dir(tile, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_grad_color(tile, lv_color_hex(0xA2CF00), 0);
    lv_obj_set_style_bg_main_stop(tile, 0, 0);
    lv_obj_set_style_bg_grad_stop(tile, 255, 0);
    lv_obj_set_style_border_width(tile, 4, 0);
    lv_obj_set_style_border_color(tile, lv_color_hex(CYBER_PURPEL), 0);
    lv_obj_set_style_border_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(tile,
                               static_cast<lv_border_side_t>(
                                   LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_RIGHT), 0);
    lv_obj_set_style_radius(tile, 0, 0);
    lv_obj_set_style_pad_all(tile, 0, 0);
    lv_obj_set_style_shadow_width(tile, 0, 0);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(tile, home_app_clicked_cb, LV_EVENT_CLICKED, (void *)app);
    lv_obj_t *header = lv_obj_create(tile);
    lv_obj_set_pos(header, -4, 0);
    lv_obj_set_size(header, HOME_APP_CARD_WIDTH, 16);
    lv_obj_set_style_bg_color(header, lv_color_hex(CYBER_PURPEL), 0);
    lv_obj_set_style_bg_opa(header, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_grad_dir(header, LV_GRAD_DIR_NONE, 0);
    lv_obj_set_style_border_width(header, 0, 0);
    lv_obj_set_style_radius(header, 0, 0);
    lv_obj_set_style_pad_all(header, 0, 0);
    lv_obj_set_style_shadow_width(header, 0, 0);
    lv_obj_remove_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *number = lv_label_create(tile);
    lv_obj_set_pos(number, 6, 0);
    lv_label_set_text_fmt(number, "#%02d", index + 1);
    lv_obj_set_style_text_color(number, lv_color_hex(CYBER_GREEN), 0);
    lv_obj_set_style_text_opa(number, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(number, &lv_font_ShareTechMono1_16, 0);

    lv_obj_t *icon = lv_image_create(tile);
    lv_image_set_src(icon, app->icon);
    lv_obj_set_pos(icon, 49, 59);
    lv_obj_set_size(icon, 80, 80);
    lv_obj_set_style_image_recolor(icon, lv_color_hex(CYBER_YELLOW_GREEN), 0);
    lv_obj_set_style_image_recolor_opa(icon, LV_OPA_COVER, 0);
    lv_obj_set_style_image_opa(icon, LV_OPA_COVER, 0);

    lv_obj_t *name = lv_label_create(tile);
    lv_obj_set_pos(name, 0, 194);
    lv_obj_set_size(name, HOME_APP_CARD_WIDTH - 8, 36);
    lv_label_set_text(name, app->name);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(name, lv_color_hex(CYBER_YELLOW_GREEN), 0);
    lv_obj_set_style_text_font(name, &lv_font_ShareTechMono1_20, 0);
    lv_obj_set_style_text_opa(name, LV_OPA_COVER, 0);
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);

    // Every visible part of the app card accepts taps and forwards events to
    // the card's single navigation handler, including its pressed feedback.
    // Let drags scroll the grid instead of treating a child as a scroll area.
    lv_obj_t *tap_targets[] = {header, number, icon, name};
    for (lv_obj_t *child : tap_targets)
    {
        lv_obj_add_flag(child, static_cast<lv_obj_flag_t>(
                                   LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_EVENT_BUBBLE));
        lv_obj_remove_flag(child, LV_OBJ_FLAG_SCROLLABLE);
    }
}

static void home_apps_create(lv_obj_t *parent)
{
    // A 576 x 520 viewport preserves the existing three-column, two-row grid.
    // Additional rows extend the scrollable content automatically.
    lv_obj_t *apps = lv_obj_create(parent);
    s_home_ui.apps = apps;
    lv_obj_remove_style_all(apps);
    lv_obj_set_pos(apps, HOME_APP_GRID_X, HOME_APP_GRID_Y);
    lv_obj_set_size(apps, HOME_APP_GRID_WIDTH, HOME_APP_GRID_HEIGHT);
    lv_obj_set_scroll_dir(apps, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(apps, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(apps, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(apps, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    lv_obj_remove_flag(apps, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
    lv_obj_remove_flag(apps, LV_OBJ_FLAG_GESTURE_BUBBLE);

    for (size_t i = 0; i < sizeof(s_home_apps) / sizeof(s_home_apps[0]); ++i)
    {
        home_app_create(apps, &s_home_apps[i], (int)i);
    }
    lv_obj_update_layout(apps);
    lv_obj_scroll_to_y(apps, s_home_apps_scroll_y, LV_ANIM_OFF);
}

static void home_status_translate_cb(void *var, int32_t value)
{
    lv_obj_set_style_translate_y(static_cast<lv_obj_t *>(var), value, 0);
}

static void home_frame_opa_cb(void *var, int32_t value)
{
    /* A full-screen RGB565A8 image is expensive to blend. Quantize the fade
     * to five visible steps and invalidate only when a step changes. */
    const lv_opa_t target = value >= LV_OPA_COVER
                                ? static_cast<lv_opa_t>(LV_OPA_COVER)
                                : static_cast<lv_opa_t>((value / 64) * 64);
    if (s_home_ui.frame_opa == target)
        return;
    s_home_ui.frame_opa = target;
    lv_obj_set_style_opa(static_cast<lv_obj_t *>(var), target, 0);
}

static void home_page_create(Page *page)
{
    s_home_ui.root = page->root;
    lv_obj_set_style_bg_color(s_home_ui.root, lv_color_hex(UI_BG), 0);
    lv_obj_set_style_pad_all(s_home_ui.root, 0, 0);
    lv_obj_set_scrollbar_mode(s_home_ui.root, LV_SCROLLBAR_MODE_OFF);
    lv_obj_remove_flag(s_home_ui.root, LV_OBJ_FLAG_SCROLLABLE);

    s_home_ui.frame = lv_image_create(s_home_ui.root);
    lv_image_set_src(s_home_ui.frame, &_jijiawaiqiebiankuang_RGB565A8_720x720);
    lv_obj_set_pos(s_home_ui.frame, 0, 0);
    lv_obj_set_size(s_home_ui.frame, 720, 720);
    s_home_ui.frame_opa = LV_OPA_TRANSP;
    lv_obj_set_style_opa(s_home_ui.frame, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(s_home_ui.frame, LV_OBJ_FLAG_CLICKABLE);

    status_bar_create();
    s_home_ui.status_bar = status_bar_get_container();
    lv_obj_set_style_translate_y(s_home_ui.status_bar, HOME_STATUS_START_Y, 0);

    home_apps_create(s_home_ui.root);

    lv_obj_t *bottom_left = lv_image_create(s_home_ui.root);
    lv_image_set_src(bottom_left, &_bot_left_checker_RGB565A8_110x32);
    lv_obj_set_pos(bottom_left, 20, 668);
    lv_obj_remove_flag(bottom_left, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *bottom_right = lv_image_create(s_home_ui.root);
    lv_image_set_src(bottom_right, &_bot_right_stripes_RGB565A8_120x32);
    lv_obj_set_pos(bottom_right, 584, 668);
    lv_obj_remove_flag(bottom_right, LV_OBJ_FLAG_CLICKABLE);

    s_home_ui.logo = page_ui_label(s_home_ui.root, "LILYGO", &lv_font_ShareTechMono1_32, CYBER_YELLOW);
    lv_obj_set_width(s_home_ui.logo, 400);
    lv_obj_set_height(s_home_ui.logo, 40);
    lv_obj_set_style_bg_opa(s_home_ui.logo, LV_OPA_TRANSP, 0);
    lv_obj_align(s_home_ui.logo, LV_ALIGN_BOTTOM_MID, 0, -PAGE_UI_BOTTOM_MARGIN);
    lv_obj_set_style_text_align(s_home_ui.logo, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_opa(s_home_ui.logo, LV_OPA_70, 0);
    s_home_ui.logo_gradient_phase = 0U;
    s_home_ui.logo_gradient_timer = lv_timer_create(
        home_logo_gradient_timer_cb, 40U, NULL);
}

static void home_page_enter(Page *page)
{
    (void)page;
    if (s_home_ui.status_bar == NULL || s_home_status_animation_started)
    {
        return;
    }
    s_home_status_animation_started = true;

    s_home_ui.frame_opa = LV_OPA_TRANSP;
    lv_obj_set_style_opa(s_home_ui.frame, LV_OPA_TRANSP, 0);
    lv_anim_t frame_anim;
    lv_anim_init(&frame_anim);
    lv_anim_set_var(&frame_anim, s_home_ui.frame);
    lv_anim_set_values(&frame_anim, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&frame_anim, HOME_FRAME_ANIM_DURATION_MS);
    lv_anim_set_path_cb(&frame_anim, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&frame_anim, home_frame_opa_cb);
    lv_anim_start(&frame_anim);

    lv_obj_set_style_translate_y(s_home_ui.logo, HOME_LOGO_START_Y, 0);
    lv_anim_t logo_anim;
    lv_anim_init(&logo_anim);
    lv_anim_set_var(&logo_anim, s_home_ui.logo);
    lv_anim_set_values(&logo_anim, HOME_LOGO_START_Y, 0);
    lv_anim_set_duration(&logo_anim, HOME_LOGO_ANIM_DURATION_MS);
    lv_anim_set_path_cb(&logo_anim, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&logo_anim, home_translate_y_cb);
    lv_anim_start(&logo_anim);

    lv_obj_set_style_translate_y(s_home_ui.status_bar, HOME_STATUS_START_Y, 0);
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, s_home_ui.status_bar);
    lv_anim_set_values(&anim, HOME_STATUS_START_Y, 0);
    lv_anim_set_duration(&anim, HOME_STATUS_ANIM_DURATION_MS);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&anim, home_status_translate_cb);
    lv_anim_start(&anim);
}

static void home_page_leave(Page *page)
{
    (void)page;
    (void)ui_page_destroy(PAGE_HOME);
}

static void home_page_destroy(Page *page)
{
    (void)page;
    if (s_home_ui.apps != NULL)
    {
        // Do not persist an elastic overscroll above the first row.
        const int32_t scroll_y = lv_obj_get_scroll_y(s_home_ui.apps);
        s_home_apps_scroll_y = scroll_y > 0 ? scroll_y : 0;
    }
    if (s_home_ui.logo_gradient_timer != NULL)
        lv_timer_del(s_home_ui.logo_gradient_timer);
    s_home_status_animation_started = false;
    memset(&s_home_ui, 0, sizeof(s_home_ui));
}

extern "C" void home_page_register(void)
{
    Page page{};

    page.id = PAGE_HOME;

    page.name = "home";

    page.on_create = home_page_create;

    page.on_enter = home_page_enter;

    page.on_destroy = home_page_destroy;

    page.on_leave = home_page_leave;
    ui_page_register(&page);
}
