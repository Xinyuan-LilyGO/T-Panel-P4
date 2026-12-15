#include "page_common.h"

enum { APP_BACK_DISTANCE_PX = 80 };
static lv_point_t press_start;

void page_ui_pointer_pressed(lv_event_t *event)
{
    lv_indev_t *input = lv_event_get_target(event);
    Page *page = ui_page_get_current();
    const bool app = page != NULL && page->on_gesture != NULL;
    lv_indev_get_point(input, &press_start);
    /* Keep the original carousel thresholds on HOME. */
    lv_indev_set_gesture_min_distance(input, app ? APP_BACK_DISTANCE_PX : 160);
    lv_indev_set_gesture_min_velocity(input, app ? 2 : 3);
}

static bool control_owns_drag(lv_obj_t *root)
{
    for (lv_obj_t *obj = lv_indev_get_active_obj(); obj && obj != root;
         obj = lv_obj_get_parent(obj))
    {
        if (lv_obj_has_class(obj, &lv_arc_class) ||
            lv_obj_has_class(obj, &lv_slider_class) ||
            lv_obj_has_class(obj, &lv_switch_class) ||
            lv_obj_has_class(obj, &lv_keyboard_class) ||
            lv_obj_has_class(obj, &lv_textarea_class))
            return true;
    }
    return false;
}

static void app_back_gesture(lv_event_t *event)
{
    lv_indev_t *input = lv_event_get_indev(event);
    if (!input || lv_indev_get_gesture_dir(input) != LV_DIR_RIGHT)
        return;

    /* Handle right swipes once, before the manager filters clickable children. */
    lv_event_stop_processing(event);
    Page *page = lv_event_get_user_data(event);
    if (!page->on_gesture || control_owns_drag(page->root))
        return;

    lv_point_t point;
    lv_indev_get_point(input, &point);
    const int32_t dx = point.x - press_start.x;
    const int32_t dy = point.y - press_start.y;
    /* LVGL already excludes active scrolls. Reject diagonal drags as well. */
    lv_indev_wait_release(input);
    if (dx >= APP_BACK_DISTANCE_PX && dx >= 2 * LV_ABS(dy))
        page->on_gesture(page, GESTURE_RIGHT);
}

void page_ui_init_app(Page *page)
{
    page_ui_apply_background(page->root);
    /* Keep a swipe starting on the background when it crosses a button. */
    lv_obj_add_flag(page->root, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(page->root, app_back_gesture,
                        LV_EVENT_GESTURE | LV_EVENT_PREPROCESS, page);
}

void page_ui_bg_gradient_draw_cb(lv_event_t *event)
{
    lv_obj_t *object = (lv_obj_t *)(lv_event_get_target(event));
    lv_layer_t *layer = lv_event_get_layer(event);
    if (object == NULL || layer == NULL)
        return;

    lv_area_t area;
    lv_obj_get_coords(object, &area);
    page_ui_draw_gradient(layer, &area);
}

void page_ui_draw_gradient(lv_layer_t *layer, const lv_area_t *area)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.base.layer = layer;
    dsc.radius = 0;
    dsc.bg_opa = LV_OPA_COVER;

    const lv_color_t top_colors[2] = {
        lv_color_hex(BG_COLOR_TOP), lv_color_hex(BG_COLOR_MID)};
    const lv_opa_t top_opacity[2] = {LV_OPA_COVER, LV_OPA_COVER};
    const uint8_t top_fractions[2] = {0, BG_GRADIENT_MID_STOP};
    lv_grad_init_stops(&dsc.bg_grad, top_colors, top_opacity, top_fractions, 2);
    dsc.bg_grad.dir = LV_GRAD_DIR_VER;
    dsc.bg_grad.extend = LV_GRAD_EXTEND_PAD;
    lv_draw_rect(layer, &dsc, area);

    const lv_color_t bottom_colors[2] = {
        lv_color_hex(BG_COLOR_BOTTOM), lv_color_hex(BG_COLOR_BOTTOM)};
    const lv_opa_t bottom_opacity[2] = {LV_OPA_TRANSP, LV_OPA_COVER};
    const uint8_t bottom_fractions[2] = {BG_GRADIENT_MID_STOP, 255};
    lv_grad_init_stops(&dsc.bg_grad, bottom_colors, bottom_opacity,
                       bottom_fractions, 2);
    dsc.bg_grad.dir = LV_GRAD_DIR_VER;
    dsc.bg_grad.extend = LV_GRAD_EXTEND_PAD;
    lv_draw_rect(layer, &dsc, area);
}

void page_ui_apply_background(lv_obj_t *object)
{
    if (object == NULL)
        return;
    lv_obj_set_style_bg_opa(object, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(object, 0, 0);
    lv_obj_set_style_radius(object, 0, 0);
    lv_obj_add_event_cb(object, page_ui_bg_gradient_draw_cb,
                        LV_EVENT_DRAW_MAIN, NULL);
}

lv_obj_t *page_ui_label(
    lv_obj_t *parent,
    const char *text,
    const lv_font_t *font,
    uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

/* Scale the original 28 px glyph while keeping its strokes 2 px wide. */
static lv_coord_t sun_icon_scale(lv_coord_t value, lv_coord_t size)
{
    return (value * size + 14) / 28;
}

static void sun_icon_draw_cb(lv_event_t *event)
{
    lv_obj_t *object = lv_event_get_target_obj(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    if (object == NULL || layer == NULL)
        return;

    lv_area_t area;
    lv_obj_get_coords(object, &area);
    const lv_coord_t size = lv_area_get_width(&area);
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.color = lv_color_hex(BG_COLOR_WHITE);
    arc.width = 2;
    arc.center.x = area.x1 + size / 2;
    arc.center.y = area.y1 + size / 2;
    arc.radius = sun_icon_scale(5, size);
    arc.start_angle = 0;
    arc.end_angle = 360;
    lv_draw_arc(layer, &arc);

    static const lv_point_t rays[][2] = {
        {{14, 1}, {14, 4}},   {{23, 5}, {21, 7}},   {{27, 14}, {24, 14}},
        {{23, 23}, {21, 21}}, {{14, 27}, {14, 24}}, {{5, 23}, {7, 21}},
        {{1, 14}, {4, 14}},   {{5, 5}, {7, 7}}};
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = lv_color_hex(BG_COLOR_WHITE);
    line.width = 2;
    line.round_start = true;
    line.round_end = true;
    for (size_t i = 0; i < sizeof(rays) / sizeof(rays[0]); ++i)
    {
        line.p1.x = area.x1 + sun_icon_scale(rays[i][0].x, size);
        line.p1.y = area.y1 + sun_icon_scale(rays[i][0].y, size);
        line.p2.x = area.x1 + sun_icon_scale(rays[i][1].x, size);
        line.p2.y = area.y1 + sun_icon_scale(rays[i][1].y, size);
        lv_draw_line(layer, &line);
    }
}

lv_obj_t *page_ui_sun_icon(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                           lv_coord_t size)
{
    if (parent == NULL || size <= 0)
        return NULL;
    lv_obj_t *icon = lv_obj_create(parent);
    lv_obj_set_size(icon, size, size);
    lv_obj_set_pos(icon, x, y);
    lv_obj_set_style_bg_opa(icon, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(icon, 0, 0);
    lv_obj_set_style_pad_all(icon, 0, 0);
    lv_obj_remove_flag(icon, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(icon, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(icon, sun_icon_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    return icon;
}

lv_obj_t *page_ui_panel(
    lv_obj_t *parent,
    lv_coord_t x,
    lv_coord_t y,
    lv_coord_t width,
    lv_coord_t height,
    uint32_t color)
{
    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_set_size(panel, width, height);
    lv_obj_set_pos(panel, x, y);
    lv_obj_set_style_bg_color(panel, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_set_style_radius(panel, 14, 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    return panel;
}

void page_ui_apply_panel_style(lv_obj_t *object, uint32_t color)
{
    lv_obj_set_style_bg_color(object, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(object, 0, 0);
    lv_obj_set_style_radius(object, 0, 0);
    lv_obj_set_style_pad_all(object, 0, 0);
    lv_obj_remove_flag(object, LV_OBJ_FLAG_SCROLLABLE);
}

static void card_nav_button(lv_obj_t *header, const char *symbol,
                            lv_align_t align, lv_coord_t x, lv_event_cb_t callback)
{
    lv_obj_t *button = lv_obj_create(header);
    lv_obj_remove_style_all(button);
    lv_obj_set_size(button, 48, 48);
    lv_obj_align(button, align, x, 0);
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(BG_COLOR_WHITE), 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_20, 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_center(page_ui_label(button, symbol, &lv_font_montserrat_24, BG_COLOR_WHITE));
}

lv_obj_t *page_ui_card_overlay(lv_obj_t *parent, const char *title,
                               lv_coord_t card_width, lv_coord_t card_height,
                               lv_event_cb_t back_callback, lv_event_cb_t close_callback,
                               lv_obj_t **card_out, lv_obj_t **title_out)
{
    lv_obj_t *overlay = lv_obj_create(parent);
    lv_obj_remove_style_all(overlay);
    lv_obj_set_size(overlay, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_style_bg_color(overlay, lv_color_hex(BG_COLOR_BOTTOM), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_70, 0);
    lv_obj_remove_flag(overlay, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_FLOATING |
                             LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_USER_1);
    lv_obj_add_event_cb(overlay, back_callback, LV_EVENT_CLICKED, NULL);

    lv_obj_t *card = lv_obj_create(overlay);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, card_width, card_height);
    lv_obj_center(card);
    lv_obj_set_style_radius(card, 28, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(BG_COLOR_CARD), 0);
    lv_obj_set_style_bg_grad_color(card, lv_color_hex(BG_COLOR_CARD_GRADIENT), 0);
    lv_obj_set_style_bg_grad_dir(card, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(BG_COLOR_WHITE), 0);
    lv_obj_set_style_border_opa(card, LV_OPA_30, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *header = lv_obj_create(card);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, LV_PCT(100), 72);
    lv_obj_remove_flag(header, LV_OBJ_FLAG_SCROLLABLE);
    card_nav_button(header, LV_SYMBOL_LEFT, LV_ALIGN_LEFT_MID, 20, back_callback);
    card_nav_button(header, LV_SYMBOL_CLOSE, LV_ALIGN_RIGHT_MID, -20, close_callback);

    lv_obj_t *heading = page_ui_label(header, title, &lv_font_Inter_18pt_ExtraBold_24,
                                      BG_COLOR_WHITE);
    lv_obj_set_width(heading, card_width - 160);
    lv_obj_set_style_text_align(heading, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(heading, LV_LABEL_LONG_DOT);
    lv_obj_center(heading);
    *card_out = card;
    if (title_out != NULL)
        *title_out = heading;
    return overlay;
}

lv_obj_t *page_ui_list_overlay(
    lv_obj_t *parent,
    const char *title,
    lv_event_cb_t close_callback,
    lv_obj_t **list_out)
{
    if (list_out != NULL)
        *list_out = NULL;
    /* 500x420 keeps the corners within the 720px round display. */
    const lv_coord_t card_width = SCREEN_WIDTH - 220;
    const lv_coord_t card_height = SCREEN_HEIGHT - 300;
    if (parent == NULL || card_width <= 160 || card_height <= 150)
        return NULL;

    lv_obj_t *card;
    lv_obj_t *overlay = page_ui_card_overlay(parent, title, card_width, card_height,
                                             close_callback, close_callback, &card, NULL);
    lv_obj_t *list = lv_obj_create(card);
    lv_obj_remove_style_all(list);
    const lv_coord_t list_top = 80;
    const lv_coord_t list_bottom = card_height - 66;
    lv_obj_set_pos(list, 20, list_top);
    lv_obj_set_size(list, card_width - 40, list_bottom - list_top);
    /* Match the card gradient while allowing scroll redraws to start here. */
    const lv_color_t top = lv_color_hex(BG_COLOR_CARD);
    const lv_color_t bottom = lv_color_hex(BG_COLOR_CARD_GRADIENT);
    lv_obj_set_style_bg_color(list, lv_color_mix(bottom, top, 255 * list_top / card_height), 0);
    lv_obj_set_style_bg_grad_color(list, lv_color_mix(bottom, top, 255 * list_bottom / card_height), 0);
    lv_obj_set_style_bg_grad_dir(list, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_style_pad_right(list, 6, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_bg_color(list, lv_color_hex(BG_COLOR_WHITE), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(list, LV_OPA_50, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(list, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(list, LV_RADIUS_CIRCLE, LV_PART_SCROLLBAR);
    lv_obj_add_flag(list, LV_OBJ_FLAG_GESTURE_BUBBLE);
    if (list_out != NULL)
        *list_out = list;

    return overlay;
}

lv_obj_t *page_ui_list_row(lv_obj_t *parent, lv_coord_t width,
                           lv_coord_t height)
{
    if (parent == NULL || width <= 0 || height <= 0)
        return NULL;
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, width, height);
    lv_obj_set_style_radius(row, 14, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(BG_COLOR_WHITE), 0);
    lv_obj_set_style_bg_opa(row, 31, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(row, lv_color_hex(BG_COLOR_WHITE), 0);
    lv_obj_set_style_border_opa(row, LV_OPA_10, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    return row;
}

lv_obj_t *page_ui_button(
    lv_obj_t *parent,
    const char *symbol,
    const char *text,
    lv_coord_t width,
    lv_coord_t height,
    lv_event_cb_t callback,
    void *user_data)
{
    lv_obj_t *button = lv_obj_create(parent);
    lv_obj_set_size(button, width, height);
    lv_obj_set_style_bg_color(button, lv_color_hex(BG_COLOR_BUTTON), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(BG_COLOR_BUTTON_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(button, 0, 0);
    lv_obj_set_style_radius(button, 0, 0);
    lv_obj_set_style_pad_all(button, 0, 0);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLLABLE);
    if (callback != NULL)
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, user_data);

    lv_obj_t *content = lv_label_create(button);
    if (text != NULL && symbol != NULL && symbol[0] != '\0')
        lv_label_set_text_fmt(
            content, "%s  %s", symbol, text);
    else if (text != NULL)
        lv_label_set_text(content, text);
    else
        lv_label_set_text(content, symbol != NULL ? symbol : "");
    lv_obj_set_style_text_font(content, &lv_font_Inter_18pt_Regular_20, 0);
    lv_obj_set_style_text_color(content, lv_color_hex(TEXT_COLOR_BUTTON), 0);
    lv_obj_center(content);
    return button;
}

lv_obj_t *page_ui_icon_button(
    lv_obj_t *parent,
    const char *symbol,
    lv_coord_t width,
    lv_coord_t height,
    lv_event_cb_t callback,
    void *user_data)
{
    lv_obj_t *button = lv_obj_create(parent);
    lv_obj_set_size(button, width, height);
    lv_obj_set_style_bg_color(button, lv_color_hex(BG_COLOR_BUTTON), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(BG_COLOR_BUTTON_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(button, 0, 0);
    lv_obj_set_style_radius(button, 14, 0);
    lv_obj_set_style_pad_all(button, 0, 0);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLLABLE);
    if (callback != NULL)
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, user_data);

    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, symbol);
    lv_obj_set_style_text_font(label, &lv_font_Inter_18pt_Regular_24, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(TEXT_COLOR_BUTTON), 0);
    lv_obj_center(label);
    return button;
}

void page_ui_back_gesture(
    Page *page,
    GestureDirection direction)
{
    if (direction != GESTURE_RIGHT)
        return;

    /* Route a swipe through the topmost card's backdrop to run page cleanup. */
    if (page && page->root)
    {
        for (uint32_t i = lv_obj_get_child_count(page->root); i > 0; --i)
        {
            lv_obj_t *child = lv_obj_get_child(page->root, i - 1);
            if (lv_obj_has_flag(child, LV_OBJ_FLAG_USER_1) &&
                !lv_obj_has_flag(child, LV_OBJ_FLAG_HIDDEN))
            {
                lv_obj_send_event(child, LV_EVENT_CLICKED, NULL);
                return;
            }
        }
    }
    ui_page_switch_async(PAGE_HOME);
}
