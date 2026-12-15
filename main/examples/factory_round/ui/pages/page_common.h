#pragma once
#include "ui/assets/fonts/app_fonts.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>
#include <sys/stat.h>
#include <ui/core/ui.h>

/* Shared Figma background used by every factory_round page.  Keep these
 * values in one place so all screens render the same blue/teal/navy blend. */

#define BG_GRADIENT_MID_STOP 94

#ifdef __cplusplus
extern "C" {
#endif

void page_ui_bg_gradient_draw_cb(lv_event_t *event);
void page_ui_draw_gradient(lv_layer_t *layer, const lv_area_t *area);
void page_ui_apply_background(lv_obj_t *object);
void page_ui_pointer_pressed(lv_event_t *event);
void page_ui_init_app(Page *page);
lv_obj_t *page_ui_label(lv_obj_t *parent, const char *text,
                        const lv_font_t *font, uint32_t color);
lv_obj_t *page_ui_sun_icon(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                           lv_coord_t size);
lv_obj_t *page_ui_panel(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                        lv_coord_t width, lv_coord_t height, uint32_t color);
void page_ui_apply_panel_style(lv_obj_t *object, uint32_t color);
/* Back and backdrop dismiss one level. Close dismisses the entire modal. */
lv_obj_t *page_ui_card_overlay(lv_obj_t *parent, const char *title,
                               lv_coord_t width, lv_coord_t height,
                               lv_event_cb_t back_callback, lv_event_cb_t close_callback,
                               lv_obj_t **card_out, lv_obj_t **title_out);
/* Shared, screen-bounded modal and scroll area for file/configuration lists. */
lv_obj_t *page_ui_list_overlay(lv_obj_t *parent, const char *title,
                               lv_event_cb_t close_callback,
                               lv_obj_t **list_out);
lv_obj_t *page_ui_list_row(lv_obj_t *parent, lv_coord_t width,
                           lv_coord_t height);
lv_obj_t *page_ui_button(lv_obj_t *parent, const char *symbol, const char *text,
                         lv_coord_t width, lv_coord_t height,
                         lv_event_cb_t callback, void *user_data);
lv_obj_t *page_ui_icon_button(lv_obj_t *parent, const char *symbol,
                              lv_coord_t width, lv_coord_t height,
                              lv_event_cb_t callback, void *user_data);
void page_ui_back_gesture(Page *page, GestureDirection direction);

#ifdef __cplusplus
}
#endif
