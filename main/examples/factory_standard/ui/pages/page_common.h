#pragma once
#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>

/* Some host filesystems do not expose dirent.d_type. */
static inline bool page_ui_entry_is_directory(const char *directory, const char *name)
{
    char path[512];
    struct stat info;
    int length = snprintf(path, sizeof(path), "%s/%s", directory, name);
    return length > 0 && (size_t)length < sizeof(path) &&
           stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

#include <stdint.h>

#include <ui/core/ui.h>

static inline lv_obj_t *page_ui_label(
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

static inline lv_obj_t *page_ui_panel(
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

static inline void page_ui_apply_panel_style(lv_obj_t *object, uint32_t color)
{
    lv_obj_set_style_bg_color(object, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(object, 0, 0);
    lv_obj_set_style_radius(object, 0, 0);
    lv_obj_set_style_pad_all(object, 0, 0);
    lv_obj_remove_flag(object, LV_OBJ_FLAG_SCROLLABLE);
}

static inline lv_obj_t *page_ui_corner_line(
    lv_obj_t *parent,
    lv_coord_t x,
    lv_coord_t y,
    lv_coord_t width,
    lv_coord_t height,
    uint32_t color)
{
    lv_obj_t *line = lv_obj_create(parent);
    lv_obj_set_size(line, width, height);
    lv_obj_set_pos(line, x, y);
    lv_obj_set_style_bg_color(line, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(line, 0, 0);
    lv_obj_set_style_radius(line, 0, 0);
    lv_obj_set_style_pad_all(line, 0, 0);
    lv_obj_set_style_shadow_width(line, 6, 0);
    lv_obj_set_style_shadow_spread(line, 1, 0);
    lv_obj_set_style_shadow_color(line, lv_color_hex(color), 0);
    lv_obj_set_style_shadow_opa(line, LV_OPA_40, 0);
    lv_obj_remove_flag(line, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                         LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_add_flag(line, LV_OBJ_FLAG_GESTURE_BUBBLE);
    return line;
}

static inline void page_ui_add_corner_brackets(
    lv_obj_t *parent,
    lv_coord_t x,
    lv_coord_t y,
    lv_coord_t width,
    lv_coord_t height,
    uint32_t color,
    lv_coord_t outward)
{
    const lv_coord_t arm = 28;
    const lv_coord_t stroke = 3;
    const lv_coord_t left = x - outward;
    const lv_coord_t top = y - outward;
    const lv_coord_t right = x + width + outward - stroke;
    const lv_coord_t bottom = y + height + outward - stroke;

    lv_obj_add_flag(parent, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    page_ui_corner_line(parent, left, top, arm, stroke, color);
    page_ui_corner_line(parent, left, top, stroke, arm, color);
    page_ui_corner_line(parent, right - arm + stroke, top, arm, stroke, color);
    page_ui_corner_line(parent, right, top, stroke, arm, color);
    page_ui_corner_line(parent, left, bottom, arm, stroke, color);
    page_ui_corner_line(parent, left, bottom - arm + stroke, stroke, arm, color);
    page_ui_corner_line(parent, right - arm + stroke, bottom, arm, stroke, color);
    page_ui_corner_line(parent, right, bottom - arm + stroke, stroke, arm, color);
}

/* Shared two-corner treatment for selectable option containers. */
static inline void page_ui_add_top_left_bottom_right_brackets(
    lv_obj_t *parent,
    lv_coord_t width,
    lv_coord_t height,
    uint32_t color,
    lv_coord_t outward = 0)
{
    constexpr lv_coord_t arm = 20;
    constexpr lv_coord_t stroke = 2;
    const lv_coord_t left = -outward;
    const lv_coord_t top = -outward;
    (void)width;
    (void)height;

    lv_obj_add_flag(parent, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    page_ui_corner_line(parent, left, top, arm, stroke, color);
    page_ui_corner_line(parent, left, top, stroke, arm, color);
    lv_obj_t *bottom_right_horizontal =
        page_ui_corner_line(parent, 0, 0, arm, stroke, color);
    lv_obj_align(bottom_right_horizontal, LV_ALIGN_BOTTOM_RIGHT, outward, outward);
    lv_obj_t *bottom_right_vertical =
        page_ui_corner_line(parent, 0, 0, stroke, arm, color);
    lv_obj_align(bottom_right_vertical, LV_ALIGN_BOTTOM_RIGHT, outward, outward);
}

static inline lv_obj_t *page_ui_button(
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
    lv_obj_set_style_bg_color(button, lv_color_hex(UI_PANEL_HL), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(UI_PRIMARY), LV_STATE_PRESSED);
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
    lv_obj_set_style_text_font(content, &lv_font_ShareTechMono1_20, 0);
    lv_obj_set_style_text_color(content, lv_color_hex(UI_TEXT), 0);
    lv_obj_center(content);
    return button;
}

static inline lv_obj_t *page_ui_icon_button(
    lv_obj_t *parent,
    const char *symbol,
    lv_coord_t width,
    lv_coord_t height,
    lv_event_cb_t callback,
    void *user_data)
{
    lv_obj_t *button = lv_obj_create(parent);
    lv_obj_set_size(button, width, height);
    lv_obj_set_style_bg_color(button, lv_color_hex(UI_PANEL_HL), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(UI_PRIMARY), LV_STATE_PRESSED);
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
    lv_obj_set_style_text_font(label, &lv_font_ShareTechMono1_24, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(UI_TEXT), 0);
    lv_obj_center(label);
    return button;
}

// Shared geometry for the 720x720 factory pages.
static constexpr lv_coord_t PAGE_UI_CONTENT_Y = 128;
static constexpr lv_coord_t PAGE_UI_BOTTOM_MARGIN = 16;

struct page_ui_header_t
{
    lv_obj_t *back;
    lv_obj_t *title;
    lv_obj_t *subtitle;
};

static inline void page_ui_chamfered_card_draw_cb(lv_event_t *event)
{
    lv_obj_t *object = static_cast<lv_obj_t *>(lv_event_get_target(event));
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t area{};
    lv_obj_get_coords(object, &area);
    const int32_t left = area.x1, top = area.y1, right = area.x2, bottom = area.y2;
    // Extend the masks past the inclusive object bounds: LVGL's triangle
    // rasterizer excludes horizontal/vertical edges on the triangle boundary.
    // Keep the diagonal on the outline while covering the entire rectangle edge,
    // including when the pressed/checked background becomes bright purple.
    lv_draw_triangle_dsc_t triangle;
    lv_draw_triangle_dsc_init(&triangle);
    triangle.color = lv_color_hex(CYBER_BG);
    triangle.p[0] = {right - 11, top - 1};
    triangle.p[1] = {right + 1, top - 1};
    triangle.p[2] = {right + 1, top + 11};
    lv_draw_triangle(layer, &triangle);
    triangle.p[0] = {left - 1, bottom - 11};
    triangle.p[1] = {left - 1, bottom + 1};
    triangle.p[2] = {left + 11, bottom + 1};
    lv_draw_triangle(layer, &triangle);
    const lv_point_precise_t outline[] = {{left, top}, {right - 10, top},
        {right, top + 10}, {right, bottom}, {left + 10, bottom},
        {left, bottom - 10}, {left, top}};
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = lv_color_hex(CYBER_PURPEL);
    line.width = 1;
    for (size_t index = 1; index < sizeof(outline) / sizeof(outline[0]); ++index)
    {
        line.p1 = outline[index - 1];
        line.p2 = outline[index];
        lv_draw_line(layer, &line);
    }
    const uint32_t accent = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(event)));
    if (accent == 0U)
        return;
    line.color = lv_color_hex(accent);
    line.width = 2;
    const lv_point_precise_t corners[][2] = {
        {{left, top + 19}, {left, top}}, {{left, top}, {left + 26, top}},
        {{right - 26, bottom}, {right, bottom}}, {{right, bottom}, {right, bottom - 19}}};
    for (const auto &corner : corners)
    {
        line.p1 = corner[0];
        line.p2 = corner[1];
        lv_draw_line(layer, &line);
    }
}

static inline lv_color_t page_ui_card_background_color(void)
{
    return lv_color_mix(lv_color_hex(CYBER_PURPEL), lv_color_hex(CYBER_BG), 28);
}

// Shared opaque purple card with chamfered corners and a purple outline.
// Keep geometry, padding, input callbacks and scrolling under the caller's control.
// Reapplying the style replaces its drawing callback instead of stacking callbacks.
static inline void page_ui_apply_card_style(lv_obj_t *object, uint32_t accent = 0U)
{
    lv_obj_set_style_bg_color(object, page_ui_card_background_color(), 0);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(object, 0, 0);
    lv_obj_set_style_radius(object, 0, 0);
    lv_obj_set_style_shadow_width(object, 0, 0);
    lv_obj_set_style_bg_color(object, lv_color_hex(CYBER_PURPEL), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(object, lv_color_hex(CYBER_PURPEL), LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, LV_STATE_CHECKED);
    lv_obj_remove_event_cb(object, page_ui_chamfered_card_draw_cb);
    lv_obj_add_event_cb(object, page_ui_chamfered_card_draw_cb, LV_EVENT_DRAW_MAIN,
                        reinterpret_cast<void *>(static_cast<uintptr_t>(accent)));
}

// Keyboard button-matrix items need part/state styles rather than card draw callbacks.
static inline void page_ui_apply_keyboard_style(lv_obj_t *keyboard)
{
    lv_obj_set_style_bg_color(keyboard, lv_color_hex(CYBER_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(keyboard, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_grad_dir(keyboard, LV_GRAD_DIR_NONE, LV_PART_MAIN);
    lv_obj_set_style_border_color(keyboard, lv_color_hex(CYBER_PURPEL), LV_PART_MAIN);
    lv_obj_set_style_border_width(keyboard, 1, LV_PART_MAIN);
    lv_obj_set_style_border_opa(keyboard, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(keyboard, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(keyboard, 0, LV_PART_MAIN);
    lv_obj_set_style_outline_width(keyboard, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(keyboard, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_row(keyboard, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_column(keyboard, 6, LV_PART_MAIN);

    const uint32_t states[] = {
        LV_STATE_DEFAULT, LV_STATE_CHECKED, LV_STATE_PRESSED,
        static_cast<uint32_t>(LV_STATE_CHECKED) | static_cast<uint32_t>(LV_STATE_PRESSED)};
    for (uint32_t state : states)
    {
        const lv_style_selector_t selector = static_cast<lv_style_selector_t>(
            static_cast<uint32_t>(LV_PART_ITEMS) | state);
        const bool pressed = (state & LV_STATE_PRESSED) != 0U;
        const bool checked = (state & LV_STATE_CHECKED) != 0U;
        lv_obj_set_style_bg_color(keyboard,
                                  pressed ? lv_color_hex(UI_ERROR) : page_ui_card_background_color(), selector);
        lv_obj_set_style_bg_opa(keyboard, LV_OPA_COVER, selector);
        lv_obj_set_style_bg_grad_dir(keyboard, LV_GRAD_DIR_NONE, selector);
        lv_obj_set_style_border_color(keyboard,
                                      lv_color_hex(pressed ? UI_ERROR : CYBER_PURPEL), selector);
        lv_obj_set_style_border_width(keyboard, 1, selector);
        lv_obj_set_style_border_opa(keyboard, LV_OPA_COVER, selector);
        lv_obj_set_style_radius(keyboard, 0, selector);
        lv_obj_set_style_shadow_width(keyboard, 0, selector);
        lv_obj_set_style_outline_width(keyboard, 0, selector);
        lv_obj_set_style_text_font(keyboard, &lv_font_ShareTechMono1_20, selector);
        lv_obj_set_style_text_color(keyboard,
                                    lv_color_hex(pressed ? CYBER_TEXT : checked ? CYBER_YELLOW_GREEN : CYBER_TEXT),
                                    selector);
    }
}

static inline void page_ui_back_clicked(lv_event_t *)
{
    ui_page_switch_async(PAGE_HOME);
}

// Match the settings header; a custom callback can override return navigation.
static inline page_ui_header_t page_ui_header(
    Page *page,
    const char *title,
    const char *subtitle = NULL,
    lv_event_cb_t back_callback = page_ui_back_clicked,
    void *user_data = NULL)
{
    page_ui_header_t header{};
    header.back = page_ui_panel(page->root, 28, 64, 48, 48, CYBER_PANEL);
    page_ui_apply_panel_style(header.back, CYBER_PANEL);
    page_ui_apply_card_style(header.back);
    lv_obj_add_flag(header.back, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(header.back, back_callback, LV_EVENT_CLICKED, user_data);
    static const lv_style_prop_t properties[] = {LV_STYLE_BG_COLOR, LV_STYLE_PROP_INV};
    static lv_style_transition_dsc_t transition;
    lv_style_transition_dsc_init(&transition, properties, lv_anim_path_ease_out, 120, 0, NULL);
    lv_obj_set_style_transition(header.back, &transition, LV_STATE_DEFAULT);
    lv_obj_set_style_transition(header.back, &transition, LV_STATE_PRESSED);

    lv_obj_t *arrow = page_ui_label(header.back, LV_SYMBOL_LEFT,
                                     &lv_font_ShareTechMono1_24, CYBER_YELLOW_GREEN);
    lv_obj_set_pos(arrow, 17, 12);
    header.title = page_ui_label(page->root, title,
                                &lv_font_ShareTechMono1_32, CYBER_YELLOW_GREEN);
    lv_obj_set_pos(header.title, 94, 67);
    if (subtitle != NULL)
    {
        header.subtitle = page_ui_label(page->root, subtitle,
                                        &lv_font_ShareTechMono1_20, 0x96909F);
        lv_obj_set_pos(header.subtitle, 480, 76);
        lv_obj_set_width(header.subtitle, 212);
        lv_label_set_long_mode(header.subtitle, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_align(header.subtitle, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_remove_flag(header.subtitle, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(header.subtitle, LV_OBJ_FLAG_GESTURE_BUBBLE);
    }
    lv_obj_t *labels[] = {arrow, header.title};
    for (lv_obj_t *label : labels)
    {
        lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(label, LV_OBJ_FLAG_GESTURE_BUBBLE);
    }
    return header;
}

static inline page_ui_header_t page_ui_setup(
    Page *page,
    const char *title,
    const char *subtitle = NULL,
    lv_event_cb_t back_callback = page_ui_back_clicked,
    void *back_user_data = NULL)
{
    lv_obj_set_style_bg_color(page->root, lv_color_hex(UI_BG), 0);
    lv_obj_set_style_pad_all(page->root, 0, 0);
    lv_obj_set_scrollbar_mode(page->root, LV_SCROLLBAR_MODE_OFF);
    lv_obj_remove_flag(page->root, LV_OBJ_FLAG_SCROLLABLE);
    return page_ui_header(page, title, subtitle, back_callback, back_user_data);
}

static inline void page_ui_back_gesture(
    Page *page,
    GestureDirection direction)
{
    (void)page;
    if (direction == GESTURE_RIGHT)
        ui_page_switch_async(PAGE_HOME);
}
