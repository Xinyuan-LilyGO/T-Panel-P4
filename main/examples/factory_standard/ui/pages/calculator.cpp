#include "page_common.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
constexpr size_t kMaxDigits = 12;
constexpr lv_coord_t kMargin = 28;
constexpr lv_coord_t kWidth = 664;
constexpr lv_coord_t kKeyWidth = 157;
constexpr lv_coord_t kKeyHeight = 64;
constexpr lv_coord_t kKeyGap = 10;
constexpr lv_coord_t kKeysY = 720 - PAGE_UI_BOTTOM_MARGIN - 5 * kKeyHeight - 4 * kKeyGap;

struct CalculatorState {
    char entry[32];
    char expression[96];
    double accumulator;
    double repeat_operand;
    char operation;
    char repeat_operation;
    bool waiting_operand;
    bool result_ready;
    const char *error;
};

struct CalculatorUi {
    lv_obj_t *display;
    lv_obj_t *entry;
    lv_obj_t *expression;
    lv_obj_t *status;
    lv_obj_t *operators[4];
};

static CalculatorState s_state;
static CalculatorUi s_ui;
constexpr char kOperators[] = "/*-+";

static void reset_state()
{
    s_state = {};
    std::strcpy(s_state.entry, "0");
}

static void translate_y(void *object, int32_t value)
{
    lv_obj_set_style_translate_y(static_cast<lv_obj_t *>(object), value, 0);
}

static void animate_readout(lv_obj_t *object, int32_t offset, uint32_t duration)
{
    lv_anim_delete(object, translate_y);
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, object);
    lv_anim_set_values(&animation, offset, 0);
    lv_anim_set_duration(&animation, duration);
    lv_anim_set_exec_cb(&animation, translate_y);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_out);
    lv_anim_start(&animation);
}

static void refresh()
{
    lv_label_set_text(s_ui.entry, s_state.error ? "ERROR" : s_state.entry);
    lv_obj_set_style_text_color(s_ui.entry,
                               lv_color_hex(s_state.error ? CYBER_MAGENTA : CYBER_YELLOW_GREEN), 0);
    lv_label_set_text(s_ui.expression, s_state.expression);
    lv_label_set_text(s_ui.status, s_state.error ? s_state.error :
                      s_state.waiting_operand ? "ENTER NUMBER" :
                      s_state.result_ready ? "RESULT" : "READY");
    lv_obj_set_style_text_color(s_ui.status,
                               lv_color_hex(s_state.error ? CYBER_MAGENTA : CYBER_MUTED), 0);
    for (size_t i = 0; i < 4; ++i) {
        if (!s_state.error && s_state.operation == kOperators[i])
            lv_obj_add_state(s_ui.operators[i], LV_STATE_CHECKED);
        else
            lv_obj_remove_state(s_ui.operators[i], LV_STATE_CHECKED);
    }
}

static bool set_value(double value)
{
    if (!std::isfinite(value)) {
        s_state.error = "NUMBER OUT OF RANGE";
        return false;
    }
    // Limit the readout to twelve significant digits; normalize negative zero.
    std::snprintf(s_state.entry, sizeof(s_state.entry), "%.12g", value == 0.0 ? 0.0 : value);
    return true;
}

static bool calculate(double left, char operation, double right)
{
    double value = left;
    switch (operation) {
    case '+': value = left + right; break;
    case '-': value = left - right; break;
    case '*': value = left * right; break;
    case '/':
        if (right == 0.0) {
            s_state.error = "CANNOT DIVIDE BY ZERO";
            return false;
        }
        value = left / right;
        break;
    default: return false;
    }
    if (!set_value(value)) return false;
    s_state.accumulator = value;
    return true;
}

static void input_digit(char key)
{
    if (s_state.error || s_state.result_ready) reset_state();
    if (s_state.waiting_operand) {
        std::strcpy(s_state.entry, "0");
        s_state.waiting_operand = false;
    }
    size_t length = std::strlen(s_state.entry);
    if (key == '.') {
        if (std::strchr(s_state.entry, '.') == nullptr &&
            std::strchr(s_state.entry, 'e') == nullptr) {
            s_state.entry[length] = '.';
            s_state.entry[length + 1] = '\0';
        }
        return;
    }
    if (std::strcmp(s_state.entry, "0") == 0 || std::strcmp(s_state.entry, "-0") == 0) {
        s_state.entry[length - 1] = key;
        return;
    }
    size_t digits = 0;
    for (const char *p = s_state.entry; *p; ++p)
        if (*p >= '0' && *p <= '9') ++digits;
    if (digits >= kMaxDigits || std::strchr(s_state.entry, 'e') != nullptr) return;
    s_state.entry[length] = key;
    s_state.entry[length + 1] = '\0';
}

static void input_operator(char operation)
{
    if (s_state.error) return;
    const double value = std::strtod(s_state.entry, nullptr);
    // Pocket-calculator semantics: chained operations execute left to right.
    if (s_state.operation && !s_state.waiting_operand) {
        if (!calculate(s_state.accumulator, s_state.operation, value)) return;
    } else if (!s_state.operation) {
        s_state.accumulator = value;
    }
    s_state.operation = operation;
    s_state.repeat_operation = 0;
    s_state.waiting_operand = true;
    s_state.result_ready = false;
    std::snprintf(s_state.expression, sizeof(s_state.expression), "%.12g %c",
                  s_state.accumulator, operation);
}

static void input_equals()
{
    if (s_state.error) return;
    const char operation = s_state.operation ? s_state.operation : s_state.repeat_operation;
    if (!operation) return;
    const double left = s_state.accumulator;
    const double right = s_state.operation ? std::strtod(s_state.entry, nullptr) : s_state.repeat_operand;
    std::snprintf(s_state.expression, sizeof(s_state.expression), "%.12g %c %.12g =",
                  left, operation, right);
    if (!calculate(left, operation, right)) return;
    s_state.repeat_operation = operation;
    s_state.repeat_operand = right;
    s_state.operation = 0;
    s_state.waiting_operand = false;
    s_state.result_ready = true;
    animate_readout(s_ui.entry, 6, 120);
}

static void input_sign()
{
    if (s_state.error) return;
    if (s_state.waiting_operand) {
        std::strcpy(s_state.entry, "0");
        s_state.waiting_operand = false;
    }
    if (s_state.entry[0] == '-') {
        std::memmove(s_state.entry, s_state.entry + 1, std::strlen(s_state.entry));
    } else {
        const size_t length = std::strlen(s_state.entry);
        std::memmove(s_state.entry + 1, s_state.entry, length + 1);
        s_state.entry[0] = '-';
    }
    if (!s_state.operation) {
        s_state.accumulator = std::strtod(s_state.entry, nullptr);
        s_state.expression[0] = '\0';
        s_state.repeat_operation = 0;
    }
}

static void input_percent()
{
    if (s_state.error || s_state.waiting_operand) return;
    double value = std::strtod(s_state.entry, nullptr) / 100.0;
    if (s_state.operation == '+' || s_state.operation == '-') value *= s_state.accumulator;
    if (!set_value(value)) return;
    if (!s_state.operation) {
        s_state.accumulator = value;
        s_state.result_ready = true;
        s_state.expression[0] = '\0';
        s_state.repeat_operation = 0;
    }
}

static void input_backspace()
{
    if (s_state.error || s_state.result_ready) {
        reset_state();
        return;
    }
    if (s_state.waiting_operand) return;
    const size_t length = std::strlen(s_state.entry);
    if (length <= 1 || (length == 2 && s_state.entry[0] == '-') ||
        std::strchr(s_state.entry, 'e') != nullptr) {
        std::strcpy(s_state.entry, "0");
    } else {
        s_state.entry[length - 1] = '\0';
    }
}

static void key_clicked(lv_event_t *event)
{
    const char *key = static_cast<const char *>(lv_event_get_user_data(event));
    if ((key[0] >= '0' && key[0] <= '9') || key[0] == '.') input_digit(key[0]);
    else if (std::strcmp(key, "AC") == 0) reset_state();
    else if (std::strcmp(key, "+/-") == 0) input_sign();
    else if (std::strcmp(key, LV_SYMBOL_BACKSPACE) == 0) input_backspace();
    else if (key[0] == '%') input_percent();
    else if (key[0] == '=') input_equals();
    else input_operator(key[0]);
    refresh();
}

static lv_obj_t *text(lv_obj_t *parent, const char *value, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = page_ui_label(parent, value, font, color);
    lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(label, LV_OBJ_FLAG_GESTURE_BUBBLE);
    return label;
}

static void create_key(lv_obj_t *root, const char *key, size_t index)
{
    const bool equals = key[0] == '=';
    const bool operation = index % 4 == 3 && !equals;
    const bool clear = std::strcmp(key, "AC") == 0;
    const bool utility = index < 3 || index == 16;
    const uint32_t accent = equals ? CYBER_YELLOW_GREEN : clear ? CYBER_MAGENTA :
                            (operation || utility) ? CYBER_PURPEL : CYBER_GRID;
    lv_obj_t *button = page_ui_button(root, nullptr, key, kKeyWidth, kKeyHeight,
                                      key_clicked, const_cast<char *>(key));
    lv_obj_set_pos(button, kMargin + (index % 4) * (kKeyWidth + 12),
                   kKeysY + (index / 4) * (kKeyHeight + kKeyGap));
    lv_obj_set_style_bg_color(button, lv_color_hex(equals ? CYBER_YELLOW_GREEN : CYBER_PANEL), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(accent), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(button, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(button, 1, 0);
    lv_obj_set_style_border_color(button, lv_color_hex(accent), 0);
    lv_obj_set_style_border_opa(button, equals ? LV_OPA_COVER : LV_OPA_50, 0);
    lv_obj_set_style_shadow_width(button, 0, 0);
    lv_obj_add_flag(button, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_t *label = lv_obj_get_child(button, 0);
    lv_obj_set_style_text_font(label, &lv_font_ShareTechMono1_32, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(equals ? CYBER_BG : clear ? CYBER_MAGENTA :
                               (operation || utility) ? CYBER_PURPEL : CYBER_TEXT), 0);
    if (operation) {
        s_ui.operators[index / 4] = button;
        lv_obj_set_style_bg_color(button, lv_color_hex(CYBER_PURPEL), LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(button, LV_OPA_20, LV_STATE_CHECKED);
        lv_obj_set_style_border_opa(button, LV_OPA_COVER, LV_STATE_CHECKED);
    }
}

static void calculator_create(Page *page)
{
    s_ui = {};
    reset_state();
    page_ui_setup(page, "CALCULATOR");
    lv_obj_set_scrollbar_mode(page->root, LV_SCROLLBAR_MODE_OFF);
    lv_obj_remove_flag(page->root, LV_OBJ_FLAG_SCROLLABLE);

    s_ui.display = page_ui_panel(page->root, kMargin, PAGE_UI_CONTENT_Y, kWidth, 192, CYBER_PANEL);
    page_ui_apply_card_style(s_ui.display, CYBER_YELLOW_GREEN);
    lv_obj_remove_flag(s_ui.display, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_ui.display, LV_OBJ_FLAG_GESTURE_BUBBLE);
    s_ui.expression = text(s_ui.display, "", &lv_font_ShareTechMono1_24, CYBER_MUTED);
    lv_obj_set_pos(s_ui.expression, 20, 24);
    lv_obj_set_size(s_ui.expression, kWidth - 40, 30);
    lv_label_set_long_mode(s_ui.expression, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_align(s_ui.expression, LV_TEXT_ALIGN_RIGHT, 0);
    s_ui.entry = text(s_ui.display, "0", &lv_font_ShareTechMono1_50, CYBER_YELLOW_GREEN);
    lv_obj_set_pos(s_ui.entry, 20, 88);
    lv_obj_set_size(s_ui.entry, kWidth - 40, 60);
    lv_obj_set_style_text_align(s_ui.entry, LV_TEXT_ALIGN_RIGHT, 0);
    s_ui.status = text(s_ui.display, "READY", &lv_font_ShareTechMono1_16, CYBER_MUTED);
    lv_obj_set_pos(s_ui.status, 20, 164);

    static const char *const keys[] = {
        "AC", "+/-", "%", "/",
        "7", "8", "9", "*",
        "4", "5", "6", "-",
        "1", "2", "3", "+",
        LV_SYMBOL_BACKSPACE, "0", ".", "="
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) create_key(page->root, keys[i], i);
    refresh();
    animate_readout(s_ui.display, 8, 180);
}

static void calculator_leave(Page *)
{
    (void)ui_page_destroy(PAGE_CALCULATOR);
}

static void calculator_destroy(Page *)
{
    s_ui = {};
    reset_state();
}
} // namespace

extern "C" void calculator_page_register(void)
{
    Page page{};
    page.id = PAGE_CALCULATOR;
    page.name = "calculator";
    page.on_create = calculator_create;
    page.on_leave = calculator_leave;
    page.on_destroy = calculator_destroy;
    page.on_gesture = page_ui_back_gesture;
    ui_page_register(&page);
}
