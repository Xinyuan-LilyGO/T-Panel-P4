#include "page_common.h"

#include "../assets/image/app_icons.h"
#include <services/weather_control.hpp>
#include <services/wifi_control.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>

namespace factory::ui {
namespace {
struct WeatherMetricUi {
  lv_obj_t *value{};
  lv_obj_t *caption{};
};

struct WeatherForecastUi {
  lv_obj_t *time{};
  lv_obj_t *condition{};
  lv_obj_t *temperature{};
};

struct WeatherUi {
  lv_obj_t *location{};
  lv_obj_t *condition{};
  lv_obj_t *temperature{};
  lv_obj_t *range{};
  lv_obj_t *feels_like{};
  lv_obj_t *current_icon{};
  lv_obj_t *status{};
  weather::Kind current_kind{weather::Kind::Unknown};
  WeatherMetricUi humidity{};
  WeatherMetricUi wind{};
  WeatherMetricUi uv{};
  WeatherForecastUi forecast[4]{};
  bool last_wifi_connected{};
};

WeatherUi s_ui;
weather::Status s_weather;

const lv_font_t kTemperatureFont = [] {
  lv_font_t font = lv_font_Inter_18pt_Regular_16;
  font.fallback = &lv_font_montserrat_14;
  return font;
}();

void weatherCurrentIconDraw(lv_event_t *event) {
  lv_obj_t *object = lv_event_get_target_obj(event);
  lv_layer_t *layer = lv_event_get_layer(event);
  const auto *kind =
      static_cast<const weather::Kind *>(lv_event_get_user_data(event));
  if (object == nullptr || layer == nullptr || kind == nullptr)
    return;

  lv_area_t area;
  lv_obj_get_coords(object, &area);
  const lv_coord_t size = lv_obj_get_width(object);
  const auto px = [size](int value) -> lv_coord_t {
    return static_cast<lv_coord_t>((value * size + 32) / 64);
  };
  const lv_color_t white = lv_color_hex(BG_COLOR_WHITE);
  const lv_color_t sun = lv_color_hex(UI_COLOR_WEATHER_SUN);
  const lv_color_t rain = lv_color_hex(UI_COLOR_WEATHER_RAIN);

  const auto shape = [&](int x, int y, int width, int height, int radius,
                         lv_color_t color) {
    lv_draw_rect_dsc_t draw;
    lv_draw_rect_dsc_init(&draw);
    draw.bg_color = color;
    draw.bg_opa = LV_OPA_COVER;
    draw.radius = px(radius);
    const lv_area_t bounds = {
        static_cast<lv_coord_t>(area.x1 + px(x)),
        static_cast<lv_coord_t>(area.y1 + px(y)),
        static_cast<lv_coord_t>(area.x1 + px(x + width) - 1),
        static_cast<lv_coord_t>(area.y1 + px(y + height) - 1)};
    lv_draw_rect(layer, &draw, &bounds);
  };
  const auto line = [&](int x1, int y1, int x2, int y2, lv_color_t color,
                        int width = 2) {
    lv_draw_line_dsc_t draw;
    lv_draw_line_dsc_init(&draw);
    draw.color = color;
    draw.width = px(width);
    draw.round_start = true;
    draw.round_end = true;
    draw.p1.x = area.x1 + px(x1);
    draw.p1.y = area.y1 + px(y1);
    draw.p2.x = area.x1 + px(x2);
    draw.p2.y = area.y1 + px(y2);
    lv_draw_line(layer, &draw);
  };
  const auto arc = [&](int x, int y, int radius, int start, int end,
                       lv_color_t color, int width = 3) {
    lv_draw_arc_dsc_t draw;
    lv_draw_arc_dsc_init(&draw);
    draw.color = color;
    draw.width = px(width);
    draw.center.x = area.x1 + px(x);
    draw.center.y = area.y1 + px(y);
    draw.radius = px(radius);
    draw.start_angle = start;
    draw.end_angle = end;
    lv_draw_arc(layer, &draw);
  };
  const auto drawSun = [&](int center_x, int center_y) {
    shape(center_x - 8, center_y - 8, 17, 17, 9, sun);
    static constexpr int rays[][4] = {{0, -18, 0, -14}, {13, -13, 10, -10},
                                      {18, 0, 14, 0},   {13, 13, 10, 10},
                                      {0, 18, 0, 14},   {-13, 13, -10, 10},
                                      {-18, 0, -14, 0}, {-13, -13, -10, -10}};
    for (const auto &ray : rays)
      line(center_x + ray[0], center_y + ray[1], center_x + ray[2],
           center_y + ray[3], sun);
  };
  const auto drawCloud = [&]() {
    shape(8, 30, 22, 18, 10, white);
    shape(20, 20, 28, 28, 15, white);
    shape(39, 29, 19, 19, 10, white);
    shape(17, 37, 34, 11, 1, white);
  };

  if (*kind == weather::Kind::Unknown)
    return;
  if (*kind == weather::Kind::Fog) {
    line(10, 21, 47, 21, white, 3);
    line(17, 32, 54, 32, white, 3);
    line(10, 43, 47, 43, white, 3);
    return;
  }
  if (*kind == weather::Kind::ClearNight) {
    arc(33, 31, 19, 62, 298, white, 6);
    shape(48, 15, 4, 4, 2, white);
    shape(52, 27, 3, 3, 2, white);
    return;
  }

  const bool sunny = *kind == weather::Kind::Sunny;
  if (sunny || *kind == weather::Kind::PartlyCloudy)
    drawSun(sunny ? 32 : 22, sunny ? 31 : 21);
  if (!sunny) {
    drawCloud();
    if (*kind == weather::Kind::Rain) {
      line(19, 53, 16, 59, rain, 3);
      line(33, 53, 30, 59, rain, 3);
      line(47, 53, 44, 59, rain, 3);
    } else if (*kind == weather::Kind::Snow) {
      static constexpr int flakes[] = {18, 33, 48};
      for (const int x : flakes) {
        line(x - 3, 54, x + 3, 60, rain);
        line(x + 3, 54, x - 3, 60, rain);
      }
    } else if (*kind == weather::Kind::Thunder) {
      line(35, 45, 28, 54, sun, 4);
      line(28, 54, 37, 54, sun, 4);
      line(37, 54, 31, 62, sun, 4);
    }
  }
}

lv_obj_t *weatherCurrentIcon(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                             lv_coord_t size, weather::Kind *kind) {
  lv_obj_t *icon = lv_obj_create(parent);
  lv_obj_remove_style_all(icon);
  lv_obj_set_pos(icon, x, y);
  lv_obj_set_size(icon, size, size);
  lv_obj_remove_flag(icon, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                      LV_OBJ_FLAG_SCROLLABLE));
  lv_obj_add_flag(icon, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_event_cb(icon, weatherCurrentIconDraw, LV_EVENT_DRAW_MAIN, kind);
  return icon;
}

lv_obj_t *weatherLabel(lv_obj_t *p, const char *t, const lv_font_t *f,
                       lv_coord_t x, lv_coord_t y, lv_coord_t w = 300,
                       lv_opa_t o = LV_OPA_COVER) {
  lv_obj_t *l = page_ui_label(p, t, f, BG_COLOR_WHITE);
  lv_obj_set_pos(l, x, y);
  lv_obj_set_width(l, w);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_opa(l, o, 0);
  return l;
}

lv_obj_t *weatherImage(lv_obj_t *p, const lv_image_dsc_t *source, lv_coord_t x,
                       lv_coord_t y, uint32_t scale = LV_SCALE_NONE,
                       lv_opa_t opacity = LV_OPA_COVER) {
  lv_obj_t *image = lv_image_create(p);
  lv_image_set_src(image, source);
  lv_image_set_scale(image, scale);
  lv_obj_set_pos(image, x, y);
  lv_obj_set_style_image_opa(image, opacity, 0);
  lv_obj_remove_flag(image, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(image, LV_OBJ_FLAG_GESTURE_BUBBLE);
  return image;
}

void weatherMetric(lv_obj_t *p, const lv_image_dsc_t *icon, const char *value,
                   const char *caption, lv_coord_t x,
                   uint32_t scale = LV_SCALE_NONE,
                   WeatherMetricUi *ui = nullptr) {
  const lv_coord_t icon_width =
      static_cast<lv_coord_t>((icon->header.w * scale + 255U) / 256U);
  if (caption != nullptr && std::strcmp(caption, "UV index") == 0)
    page_ui_sun_icon(p, x + (160 - 28) / 2, 360, 28);
  else
    weatherImage(p, icon, x + (160 - icon_width) / 2, 360, scale);
  lv_obj_t *value_label =
      weatherLabel(p, value, &lv_font_Inter_18pt_Regular_16, x, 398, 160);
  lv_obj_t *caption_label = weatherLabel(
      p, caption, &lv_font_Inter_18pt_Regular_16, x, 426, 160, LV_OPA_90);
  if (ui != nullptr) {
    ui->value = value_label;
    ui->caption = caption_label;
  }
}

void weatherForecast(lv_obj_t *p, lv_coord_t x, WeatherForecastUi &ui) {
  const auto *font = &lv_font_Inter_18pt_Regular_16;
  ui.time = weatherLabel(p, "--", font, x, 472, 110, LV_OPA_80);
  ui.condition = weatherLabel(p, "--", font, x, 510, 110);
  ui.temperature =
      weatherLabel(p, "--", &kTemperatureFont, x, 548, 110, LV_OPA_90);
}

void setLabel(lv_obj_t *label, const char *text) {
  if (!text || !*text)
    text = "--";
  if (std::strcmp(lv_label_get_text(label), text) != 0)
    lv_label_set_text(label, text);
}

const char *conditionText(weather::Kind kind) {
  return kind == weather::Kind::Unknown ? "--" : weather::condition(kind);
}

void setReading(lv_obj_t *label, std::optional<int> value,
                const char *suffix = "", const char *prefix = "") {
  if (!value) {
    setLabel(label, "--");
    return;
  }
  char text[40];
  std::snprintf(text, sizeof(text), "%s%d%s", prefix, *value, suffix);
  setLabel(label, text);
}

void updateWeatherUi(Page *page) {
  (void)page;
  const bool connected = wifi_control_is_connected();
  weather::read(s_weather);
  const bool available = connected && s_weather.has_data &&
                         s_weather.state == weather::State::Ready;
  static const weather::Snapshot empty{};
  const auto &data = available ? s_weather.data : empty;
  setLabel(s_ui.location, data.location.city);
  setLabel(s_ui.condition, conditionText(data.kind));
  setReading(s_ui.temperature, data.temperature);
  constexpr const char *degree = "\xC2\xB0";
  const auto &today = data.days[0];
  char text[48];
  if (today.high || today.low) {
    char high[12] = "--", low[12] = "--";
    if (today.high)
      std::snprintf(high, sizeof(high), "%d%s", *today.high, degree);
    if (today.low)
      std::snprintf(low, sizeof(low), "%d%s", *today.low, degree);
    std::snprintf(text, sizeof(text), "H: %s  L: %s", high, low);
    setLabel(s_ui.range, text);
  } else {
    setLabel(s_ui.range, "--");
  }
  setReading(s_ui.feels_like, data.feels_like, degree, "Feels like ");
  if (s_ui.current_kind != data.kind) {
    s_ui.current_kind = data.kind;
    lv_obj_invalidate(s_ui.current_icon);
  }

  setReading(s_ui.humidity.value, data.humidity, "%");
  std::optional<int> wind_kmh;
  if (data.wind_speed)
    wind_kmh = static_cast<int>(std::lround(*data.wind_speed * 3.6f));
  setReading(s_ui.wind.value, wind_kmh, " km/h");
  if (data.uv_index) {
    std::snprintf(text, sizeof(text), "%.1f", *data.uv_index);
    setLabel(s_ui.uv.value, text);
  } else {
    setLabel(s_ui.uv.value, "--");
  }

  auto &now = s_ui.forecast[0];
  setLabel(now.time, available ? "Now" : "--");
  setLabel(now.condition, conditionText(data.kind));
  setReading(now.temperature, data.temperature, degree);
  for (int i = 1; i < 4; ++i) {
    const auto &hour = data.hours[i - 1];
    auto &ui = s_ui.forecast[i];
    setLabel(ui.time, hour.time);
    setLabel(ui.condition, conditionText(hour.kind));
    setReading(ui.temperature, hour.temperature, degree);
  }

  if (!connected)
    setLabel(s_ui.status, "CONNECT WI-FI TO GET WEATHER");
  else if (s_weather.message[0])
    setLabel(s_ui.status, s_weather.message);
  else
    setLabel(s_ui.status, available ? "WEATHER UPDATED"
                                    : "GETTING WEATHER FOR CURRENT IP...");
}

void weatherTimer(Page *page) {
  const bool wifi_connected = wifi_control_is_connected();
  if (wifi_connected && !s_ui.last_wifi_connected)
    (void)weather::refresh(true);
  s_ui.last_wifi_connected = wifi_connected;
  if (wifi_connected)
    (void)weather::refresh();
  updateWeatherUi(page);
}

void weatherCreate(Page *page) {
  if (!page || !page->root)
    return;
  lv_obj_t *r = page->root;
  lv_obj_remove_style_all(r);
  lv_obj_set_size(r, 720, 720);
  page_ui_init_app(page);
  weatherLabel(r, "Weather", &lv_font_Inter_18pt_ExtraBold_36, 160, 38, 400);
  weatherImage(r, &weather_location, 282, 126);
  s_ui.location =
      weatherLabel(r, "--", &lv_font_Inter_18pt_Regular_20, 310, 126, 160);
  s_ui.current_icon = weatherCurrentIcon(r, 147, 200, 96, &s_ui.current_kind);
  s_ui.condition =
      weatherLabel(r, "--", &lv_font_Inter_18pt_Regular_20, 120, 294, 150);
  s_ui.temperature =
      weatherLabel(r, "--", &lv_font_Inter_18pt_ExtraBold_112, 300, 178, 260);
  s_ui.range = weatherLabel(r, "--", &kTemperatureFont, 334, 280, 220);
  s_ui.feels_like =
      weatherLabel(r, "--", &kTemperatureFont, 334, 304, 220, LV_OPA_80);
  lv_obj_t *line = page_ui_panel(r, 120, 338, 480, 1, BG_COLOR_WHITE);
  lv_obj_set_style_bg_opa(line, LV_OPA_20, 0);
  weatherMetric(r, &weather_humidity, "--", "Humidity", 110, LV_SCALE_NONE,
                &s_ui.humidity);
  weatherMetric(r, &weather_wind, "--", "Wind", 280, LV_SCALE_NONE, &s_ui.wind);
  weatherMetric(r, &weather_sun, "--", "UV index", 450, 56, &s_ui.uv);
  for (int i = 0; i < 4; ++i)
    weatherForecast(r, 112 + i * 130, s_ui.forecast[i]);
  s_ui.status = weatherLabel(r, "", &lv_font_Inter_18pt_Regular_16, 60, 610,
                             600, LV_OPA_80);
  s_ui.last_wifi_connected = wifi_control_is_connected();
  if (s_ui.last_wifi_connected)
    (void)weather::refresh(true);
  updateWeatherUi(page);
}
void weatherDestroy(Page *) { s_ui = {}; }
void weatherLeave(Page *) { (void)ui_page_destroy(PAGE_WEATHER); }
} // namespace
} // namespace factory::ui
extern "C" void weather_page_register(void) {
  Page p{};
  p.id = PAGE_WEATHER;
  p.name = "weather";
  p.on_create = factory::ui::weatherCreate;
  p.on_destroy = factory::ui::weatherDestroy;
  p.on_leave = factory::ui::weatherLeave;
  p.page_timer = factory::ui::weatherTimer;
  p.timer_interval_ms = 250;
  p.on_gesture = page_ui_back_gesture;
  (void)ui_page_register(&p);
}
