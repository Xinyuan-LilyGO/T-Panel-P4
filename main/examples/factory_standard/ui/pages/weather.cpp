#include "page_common.h"
#include <app/services/weather_control.hpp>
#include <cstring>
#include <initializer_list>
#include <limits>

namespace
{
    using WeatherKind = weather::Kind;
    constexpr size_t kForecastDays = weather::kForecastDays;
    constexpr size_t kForecastHours = weather::kForecastHours;
    weather::Status s_status, s_incoming;
    struct WeatherUi {
        lv_obj_t *content{}, *caption{}, *status{}, *refresh{};
    } s_ui;
    // Keep the existing monospaced lettering and resolve the missing degree sign
    // through LVGL's configured default font, without changing shared assets.
    static const lv_font_t kTemperatureFont20 = []
    {
        lv_font_t font = lv_font_ShareTechMono1_20;
        font.fallback = LV_FONT_DEFAULT;
        return font;
    }();
    static const lv_font_t kTemperatureFont24 = []
    {
        lv_font_t font = lv_font_ShareTechMono1_24;
        font.fallback = LV_FONT_DEFAULT;
        return font;
    }();
    constexpr const char *kCelsius = "\xC2\xB0"
                                     "C";

    static void gesture_passthrough(lv_obj_t *object)
    {
        lv_obj_remove_flag(object, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                              LV_OBJ_FLAG_SCROLLABLE));
        lv_obj_add_flag(object, LV_OBJ_FLAG_GESTURE_BUBBLE);
    }

    static lv_obj_t *text(lv_obj_t *parent, const char *value, lv_coord_t x, lv_coord_t y,
                          const lv_font_t *font, uint32_t color)
    {
        lv_obj_t *label = page_ui_label(parent, value, font, color);
        lv_obj_set_pos(label, x, y);
        gesture_passthrough(label);
        return label;
    }

    static lv_obj_t *block(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                           lv_coord_t width, lv_coord_t height, uint32_t color)
    {
        lv_obj_t *object = page_ui_panel(parent, x, y, width, height, color);
        page_ui_apply_panel_style(object, color);
        gesture_passthrough(object);
        return object;
    }

    static void centered_text(lv_obj_t *parent, const char *value, lv_coord_t y,
                              const lv_font_t *font, uint32_t color)
    {
        lv_obj_t *label = text(parent, value, 0, y, font, color);
        // Parent geometry is resolved during layout; use a percentage rather than
        // querying its width while the new object still has no computed size.
        lv_obj_set_width(label, lv_pct(100));
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    }

    // Draw all conditions with the same small set of LVGL primitives, without
    // additional bitmap assets, fonts, timers or persistent drawing buffers.
    static void icon_draw(lv_event_t *event)
    {
        const auto kind = *static_cast<const WeatherKind *>(lv_event_get_user_data(event));
        lv_obj_t *object = lv_event_get_target_obj(event);
        lv_layer_t *layer = lv_event_get_layer(event);
        lv_area_t area;
        lv_obj_get_coords(object, &area);
        const int size = lv_obj_get_width(object);
        auto px = [size](int value)
        { return value * size / 64; };
        auto shape = [&](int x, int y, int width, int height, int radius, uint32_t color)
        {
            lv_draw_rect_dsc_t descriptor;
            lv_draw_rect_dsc_init(&descriptor);
            descriptor.bg_color = lv_color_hex(color);
            descriptor.bg_opa = LV_OPA_COVER;
            descriptor.radius = px(radius);
            lv_area_t bounds = {area.x1 + px(x), area.y1 + px(y),
                                area.x1 + px(x + width) - 1, area.y1 + px(y + height) - 1};
            lv_draw_rect(layer, &descriptor, &bounds);
        };
        auto line = [&](int x1, int y1, int x2, int y2, uint32_t color)
        {
            lv_draw_line_dsc_t descriptor;
            lv_draw_line_dsc_init(&descriptor);
            descriptor.color = lv_color_hex(color);
            descriptor.width = size >= 64 ? 3 : 2;
            descriptor.round_start = true;
            descriptor.round_end = true;
            descriptor.p1.x = area.x1 + px(x1);
            descriptor.p1.y = area.y1 + px(y1);
            descriptor.p2.x = area.x1 + px(x2);
            descriptor.p2.y = area.y1 + px(y2);
            lv_draw_line(layer, &descriptor);
        };
        if (kind == WeatherKind::Unknown) {
            shape(28, 15, 8, 8, 4, CYBER_MUTED);
            shape(28, 30, 8, 20, 0, CYBER_MUTED);
            return;
        }
        if (kind == WeatherKind::Fog) {
            for (int row = 0; row < 3; ++row) line(12, 20 + row * 12, 52, 20 + row * 12, CYBER_MUTED);
            return;
        }
        if (kind == WeatherKind::ClearNight)
        {
            shape(14, 11, 38, 38, 20, CYBER_YELLOW_GREEN);
            shape(27, 5, 34, 34, 18, CYBER_PANEL);
            return;
        }
        const bool sunny = kind == WeatherKind::Sunny;
        if (sunny || kind == WeatherKind::PartlyCloudy)
        {
            const int cx = sunny ? 32 : 24;
            const int cy = sunny ? 30 : 22;
            shape(cx - 10, cy - 10, 21, 21, 11, CYBER_YELLOW_GREEN);
            constexpr int rays[][4] = {
                {0, -22, 0, -17}, {16, -16, 12, -12}, {22, 0, 17, 0}, {16, 16, 12, 12}, {0, 22, 0, 17}, {-16, 16, -12, 12}, {-22, 0, -17, 0}, {-16, -16, -12, -12}};
            for (const auto &ray : rays)
                line(cx + ray[0], cy + ray[1], cx + ray[2], cy + ray[3], CYBER_YELLOW_GREEN);
        }
        if (!sunny)
        {
            shape(10, 27, 22, 22, 11, CYBER_PURPEL);
            shape(23, 18, 27, 28, 14, CYBER_PURPEL);
            shape(39, 29, 19, 20, 10, CYBER_PURPEL);
            shape(20, 36, 29, 13, 0, CYBER_PURPEL);
            if (kind == WeatherKind::Rain)
            {
                line(20, 53, 17, 59, CYBER_PURPEL);
                line(34, 53, 31, 59, CYBER_PURPEL);
                line(48, 53, 45, 59, CYBER_PURPEL);
            }
            if (kind == WeatherKind::Snow) {
                for (int x : {18, 33, 48}) {
                    line(x - 2, 54, x + 2, 58, CYBER_TEXT);
                    line(x + 2, 54, x - 2, 58, CYBER_TEXT);
                }
            }
            if (kind == WeatherKind::Thunder) {
                line(35, 45, 28, 54, CYBER_YELLOW_GREEN);
                line(28, 54, 37, 54, CYBER_YELLOW_GREEN);
                line(37, 54, 31, 62, CYBER_YELLOW_GREEN);
            }
        }
    }

    static void weather_icon(lv_obj_t *parent, const WeatherKind *kind,
                             lv_coord_t x, lv_coord_t y, lv_coord_t size)
    {
        lv_obj_t *icon = lv_obj_create(parent);
        lv_obj_remove_style_all(icon);
        lv_obj_set_pos(icon, x, y);
        lv_obj_set_size(icon, size, size);
        gesture_passthrough(icon);
        lv_obj_add_event_cb(icon, icon_draw, LV_EVENT_DRAW_MAIN, const_cast<WeatherKind *>(kind));
    }


    static void calendar_create(lv_obj_t *root)
    {
        const auto &today = s_status.data.today;
        const int first_weekday = (today.weekday - (today.day - 1) % 7 + 7) % 7;
        const int month_days = weather::days_in_month(today.year, today.month);
        const int previous_days = weather::days_in_month(today.year - (today.month == 1),
                                                          today.month == 1 ? 12 : today.month - 1);
        lv_obj_t *panel = block(root, 28, 0, 404, 346, CYBER_PANEL);
        page_ui_apply_card_style(panel);
        text(panel, weather::month(today.month), 18, 16, &lv_font_ShareTechMono1_24, CYBER_TEXT);
        char year[8];
        snprintf(year, sizeof(year), "%04d", today.year);
        text(panel, year, 326, 20, &lv_font_ShareTechMono1_20, CYBER_GREEN);
        block(panel, 18, 54, 368, 1, CYBER_GRID);
        for (int column = 0; column < 7; ++column) {
            lv_obj_t *label = text(panel, weather::weekday(column), 14 + column * 54, 68,
                                   &lv_font_ShareTechMono1_16, column >= 5 ? CYBER_GREEN : CYBER_MUTED);
            lv_obj_set_width(label, 50);
            lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        }
        for (int index = 0; index < 42; ++index) {
            const int offset = index - first_weekday + 1;
            const bool in_month = offset > 0 && offset <= month_days;
            const int day = offset <= 0 ? previous_days + offset : offset > month_days ? offset - month_days : offset;
            const bool selected = in_month && day == today.day;
            const bool forecast = offset >= today.day && offset < today.day + static_cast<int>(kForecastDays);
            lv_obj_t *cell = block(panel, 14 + (index % 7) * 54, 99 + (index / 7) * 36,
                                   50, 32, selected ? CYBER_YELLOW_GREEN : forecast ? CYBER_GRID : CYBER_PANEL);
            if (!selected && !forecast)
                lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, 0);
            char number[4];
            snprintf(number, sizeof(number), "%02d", day);
            centered_text(cell, number, 4, &lv_font_ShareTechMono1_20,
                           selected ? CYBER_BG : forecast ? CYBER_GREEN : in_month ? CYBER_TEXT : CYBER_MUTED);
            if (!in_month && !forecast) lv_obj_set_style_text_opa(lv_obj_get_child(cell, 0), LV_OPA_40, 0);
            if (forecast && !selected) block(cell, 22, 27, 6, 2, CYBER_PURPEL);
        }
        char today_text[24];
        snprintf(today_text, sizeof(today_text), "%02d / TODAY", today.day);
        text(panel, today_text, 18, 322, &lv_font_ShareTechMono1_16, CYBER_YELLOW_GREEN);
        text(panel, "7-DAY OUTLOOK", 266, 322, &lv_font_ShareTechMono1_16, CYBER_GREEN);
    }

    static void right_value(lv_obj_t *parent, const char *value, int y, const lv_font_t *font)
    {
        lv_obj_t *label = text(parent, value, 0, y, font, CYBER_TEXT);
        lv_obj_align(label, LV_ALIGN_TOP_RIGHT, -18, y);
    }

    static void current_weather_create(lv_obj_t *root)
    {
        const auto &data = s_status.data;
        lv_obj_t *panel = block(root, 448, 0, 244, 346, CYBER_PANEL);
        page_ui_apply_card_style(panel, CYBER_YELLOW_GREEN);
        lv_obj_t *city = text(panel, data.location.city, 18, 16, &lv_font_ShareTechMono1_24, CYBER_TEXT);
        lv_obj_set_width(city, 208);
        lv_label_set_long_mode(city, LV_LABEL_LONG_MODE_DOTS);
        char value[64];
        snprintf(value, sizeof(value), "%s %02d/%02d", weather::weekday(data.today.weekday),
                  data.today.month, data.today.day);
        text(panel, value, 18, 50, &lv_font_ShareTechMono1_16, CYBER_MUTED);
        weather_icon(panel, &data.kind, 152, 82, 72);
        snprintf(value, sizeof(value), "%d", data.temperature);
        lv_obj_t *temperature = text(panel, value, 18, 90, &lv_font_ShareTechMono1_50, CYBER_YELLOW_GREEN);
        lv_obj_t *unit = text(panel, kCelsius, 0, 0, &kTemperatureFont24, CYBER_YELLOW_GREEN);
        lv_obj_align_to(unit, temperature, LV_ALIGN_OUT_RIGHT_MID, 4, 6);
        text(panel, weather::condition(data.kind), 18, 158, &lv_font_ShareTechMono1_24, CYBER_TEXT);
        snprintf(value, sizeof(value), "H %d%s / L %d%s", data.days[0].high, kCelsius, data.days[0].low, kCelsius);
        text(panel, value, 18, 195, &kTemperatureFont20, CYBER_MUTED);
        block(panel, 18, 233, 208, 1, CYBER_GRID);
        text(panel, "FEELS LIKE", 18, 250, &lv_font_ShareTechMono1_16, CYBER_MUTED);
        snprintf(value, sizeof(value), "%d%s", data.feels_like, kCelsius);
        right_value(panel, value, 248, &kTemperatureFont20);
        text(panel, "HUMIDITY", 18, 281, &lv_font_ShareTechMono1_16, CYBER_MUTED);
        snprintf(value, sizeof(value), "%d %%", data.humidity);
        right_value(panel, value, 279, &lv_font_ShareTechMono1_20);
        snprintf(value, sizeof(value), "WIND / %s", weather::wind_direction(data.wind_direction));
        text(panel, value, 18, 312, &lv_font_ShareTechMono1_16, CYBER_MUTED);
        snprintf(value, sizeof(value), "%.1f M/S", static_cast<double>(data.wind_speed));
        right_value(panel, value, 310, &lv_font_ShareTechMono1_20);
    }

    static void forecast_create(lv_obj_t *root)
    {
        text(root, "7-DAY FORECAST", 28, 366, &lv_font_ShareTechMono1_20, CYBER_GREEN);
        lv_obj_t *units = text(root, "HIGH / LOW", 0, 370, &lv_font_ShareTechMono1_16, CYBER_MUTED);
        lv_obj_align(units, LV_ALIGN_TOP_RIGHT, -28, 370);
        lv_obj_t *panel = block(root, 28, 404, 664, 180, CYBER_PANEL);
        page_ui_apply_card_style(panel);
        for (size_t i = 0; i < kForecastDays; ++i) {
            const auto &day = s_status.data.days[i];
            lv_obj_t *column = block(panel, 3 + i * 94, 0, 94, 180, CYBER_PANEL);
            lv_obj_set_style_bg_opa(column, LV_OPA_TRANSP, 0);
            centered_text(column, i == 0 ? "TODAY" : weather::weekday(day.date.weekday), 12,
                           &lv_font_ShareTechMono1_20, i == 0 ? CYBER_YELLOW_GREEN : CYBER_TEXT);
            char value[24];
            snprintf(value, sizeof(value), "%02d/%02d", day.date.month, day.date.day);
            centered_text(column, value, 39, &lv_font_ShareTechMono1_16, CYBER_MUTED);
            weather_icon(column, &day.kind, 23, 62, 48);
            centered_text(column, weather::condition(day.kind), 111, &lv_font_ShareTechMono1_16, CYBER_MUTED);
            // Separate rows accommodate negative and three-digit temperatures.
            snprintf(value, sizeof(value), "%d%s", day.high, kCelsius);
            centered_text(column, value, 132, &kTemperatureFont20, i == 0 ? CYBER_YELLOW_GREEN : CYBER_TEXT);
            snprintf(value, sizeof(value), "%d%s", day.low, kCelsius);
            centered_text(column, value, 156, &kTemperatureFont20, CYBER_MUTED);
            if (i != 0) block(column, 0, 14, 1, 152, CYBER_GRID);
        }
    }

    static void hourly_forecast_create(lv_obj_t *root)
    {
        const auto &hours = s_status.data.hours;
        text(root, "12-HOUR FORECAST", 28, 608, &lv_font_ShareTechMono1_20, CYBER_GREEN);
        char dates[32];
        snprintf(dates, sizeof(dates), "%02d/%02d - %02d/%02d", hours[0].date.month, hours[0].date.day,
                  hours[kForecastHours - 1].date.month, hours[kForecastHours - 1].date.day);
        lv_obj_t *range = text(root, dates, 0, 612, &lv_font_ShareTechMono1_16, CYBER_MUTED);
        lv_obj_align(range, LV_ALIGN_TOP_RIGHT, -28, 612);
        lv_obj_t *panel = block(root, 28, 646, 664, 268, CYBER_PANEL);
        page_ui_apply_card_style(panel);
        for (size_t i = 0; i < kForecastHours; ++i) {
            const auto &hour = hours[i];
            const int column_index = i % 6;
            const int row = i / 6;
            lv_obj_t *column = block(panel, 2 + column_index * 110, row * 134, 110, 134, CYBER_PANEL);
            lv_obj_set_style_bg_opa(column, LV_OPA_TRANSP, 0);
            centered_text(column, hour.time, 12, &lv_font_ShareTechMono1_20,
                           i == 0 ? CYBER_YELLOW_GREEN : CYBER_TEXT);
            weather_icon(column, &hour.kind, 33, 42, 44);
            char temperature[24];
            snprintf(temperature, sizeof(temperature), "%d%s", hour.temperature, kCelsius);
            centered_text(column, temperature, 102, &kTemperatureFont20,
                           i == 0 ? CYBER_YELLOW_GREEN : CYBER_TEXT);
            if (column_index != 0) block(column, 0, 12, 1, 110, CYBER_GRID);
        }
        block(panel, 14, 133, 636, 1, CYBER_GRID);
        text(root, "Weather: Open-Meteo / Location: ipwho.is", 28, 928, &lv_font_ShareTechMono1_16, CYBER_MUTED);
    }

    static void content_gesture(lv_event_t *event)
    {
        lv_indev_t *input = lv_indev_active();
        if (input != nullptr && lv_indev_get_gesture_dir(input) == LV_DIR_RIGHT)
            page_ui_back_gesture(static_cast<Page *>(lv_event_get_user_data(event)), GESTURE_RIGHT);
    }

    static void render_content(Page *page)
    {
        const int32_t scroll = s_ui.content ? lv_obj_get_scroll_y(s_ui.content) : 0;
        if (s_ui.content) lv_obj_delete(s_ui.content);
        s_ui.content = block(page->root, 0, 152, 720, 720 - PAGE_UI_BOTTOM_MARGIN - 152, CYBER_BG);
        lv_obj_t *content = s_ui.content;
        lv_obj_add_flag(content, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
        lv_obj_set_scroll_dir(content, LV_DIR_VER);
        lv_obj_remove_flag(content, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLL_CHAIN_VER |
            LV_OBJ_FLAG_SCROLL_CHAIN_HOR | LV_OBJ_FLAG_GESTURE_BUBBLE | LV_OBJ_FLAG_SCROLL_ELASTIC));
        lv_obj_set_scrollbar_mode(content, LV_SCROLLBAR_MODE_AUTO);
        lv_obj_set_style_bg_color(content, lv_color_hex(CYBER_GREEN), LV_PART_SCROLLBAR);
        lv_obj_set_style_width(content, 3, LV_PART_SCROLLBAR);
        lv_obj_add_event_cb(content, content_gesture, LV_EVENT_GESTURE, page);
        if (s_status.has_data) {
            calendar_create(content);
            current_weather_create(content);
            forecast_create(content);
            hourly_forecast_create(content);
            lv_obj_update_layout(content);
            const int32_t limit = lv_obj_get_scroll_top(content) + lv_obj_get_scroll_bottom(content);
            lv_obj_scroll_to_y(content, scroll < limit ? scroll : limit, LV_ANIM_OFF);
        } else {
            text(content, s_status.state == weather::State::Failed ? "WEATHER UNAVAILABLE" : "GETTING LOCAL WEATHER",
                  28, 140, &lv_font_ShareTechMono1_28, CYBER_TEXT);
            text(content, s_status.state == weather::State::Failed ? "Check Wi-Fi, then tap refresh." :
                  "Finding your city from your public IP...", 28, 190, &lv_font_ShareTechMono1_16, CYBER_MUTED);
        }
    }

    static void update(Page *page)
    {
        weather::read(s_incoming);
        if (s_ui.content && s_incoming.revision == s_status.revision) return;
        const bool rebuild = !s_ui.content || s_incoming.data_revision != s_status.data_revision ||
                             (!s_incoming.has_data && s_incoming.state != s_status.state);
        s_status = s_incoming;
        if (rebuild) render_content(page);
        char caption[48];
        if (s_status.has_data) {
            const auto &first = s_status.data.days[0].date;
            const auto &last = s_status.data.days[kForecastDays - 1].date;
            snprintf(caption, sizeof(caption), "%02d/%02d - %02d/%02d", first.month, first.day, last.month, last.day);
        } else snprintf(caption, sizeof(caption), "IP LOCATION");
        lv_label_set_text(s_ui.caption, caption);
        char status[160];
        if (s_status.has_data && s_status.state == weather::State::Failed)
            snprintf(status, sizeof(status), "LAST UPDATE %s / %s", s_status.data.updated_time, s_status.message);
        else snprintf(status, sizeof(status), "%s", s_status.message);
        lv_label_set_text(s_ui.status, status);
        lv_obj_set_style_text_color(s_ui.status,
            lv_color_hex(s_status.state == weather::State::Failed ? CYBER_MAGENTA : CYBER_MUTED), 0);
        if (s_status.state == weather::State::Loading) lv_obj_add_state(s_ui.refresh, LV_STATE_DISABLED);
        else lv_obj_remove_state(s_ui.refresh, LV_STATE_DISABLED);
    }

    static void refresh_clicked(lv_event_t *event)
    {
        (void)weather::refresh(true);
        update(static_cast<Page *>(lv_event_get_user_data(event)));
    }
    static void weather_timer(Page *page)
    {
        (void)weather::refresh();
        update(page);
    }
    static void weather_create(Page *page)
    {
        s_ui = {};
        s_status = {};
        s_status.revision = std::numeric_limits<uint32_t>::max();
        const page_ui_header_t header = page_ui_setup(page, "WEATHER", "IP LOCATION");
        s_ui.caption = header.subtitle;
        lv_obj_set_size(s_ui.caption, 260, 24);
        lv_obj_set_pos(s_ui.caption, 370, 76);
        lv_obj_set_style_text_font(s_ui.caption, &lv_font_ShareTechMono1_16, 0);
        s_ui.status = text(page->root, "", 28, 120, &lv_font_ShareTechMono1_16, CYBER_MUTED);
        lv_obj_set_width(s_ui.status, 664);
        lv_label_set_long_mode(s_ui.status, LV_LABEL_LONG_MODE_CLIP);
        s_ui.refresh = page_ui_icon_button(page->root, LV_SYMBOL_REFRESH, 36, 32, refresh_clicked, page);
        lv_obj_set_pos(s_ui.refresh, 656, 68);
        lv_obj_set_style_radius(s_ui.refresh, 0, 0);
        (void)weather::refresh();
        update(page);
    }
    static void weather_destroy(Page *) { s_ui = {}; }
    static void weather_leave(Page *) { (void)ui_page_destroy(PAGE_WEATHER); }
} // namespace

extern "C" void weather_page_register(void)
{
    Page page{};
    page.id = PAGE_WEATHER;
    page.name = "weather";
    page.on_create = weather_create;
    page.on_leave = weather_leave;
    page.on_destroy = weather_destroy;
    page.page_timer = weather_timer;
    page.timer_interval_ms = 250;
    page.on_gesture = page_ui_back_gesture;
    ui_page_register(&page);
}
