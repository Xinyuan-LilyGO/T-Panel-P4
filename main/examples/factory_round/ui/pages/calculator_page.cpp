#include "page_common.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace factory::ui {
namespace {

/* ---------------------------------------------------------------------------
 * Layout
 *
 * The page follows the Figma frame on the 720x720 round panel: a 4x5 keypad
 * of 86x60 keys with a 30px radius (a full half circle per corner) inside a
 * 372px wide container at (174, 238).  Five 60px rows with 12px gaps need
 * 348px, so the container is 348px tall; a 248px container cannot hold five
 * 60px rows without overlap.
 *
 * Text anchors are label y positions computed from the generated font tables.
 * With the default zero label padding the glyph ink starts at
 *     y + (line_height - base_line) - glyph_box_height - glyph_ofs_y
 * and each anchor below keeps the ink on the frame's text band.
 * ------------------------------------------------------------------------- */
constexpr int kCanvasSize = 720;
constexpr int kTextWidth = 380;
constexpr int kTextX = (kCanvasSize - kTextWidth) / 2;

constexpr int kTitleY = 44;   /* ink 47..79,  ExtraBold 36 */
constexpr int kExprY = 117;   /* ink 120..141, Regular 24  */
constexpr int kResultY = 157; /* ink 163..219, ExtraBold 64 */
constexpr int kFooterY = 609; /* ink 610..625, Regular 16  */

constexpr int kKeyWidth = 86;
constexpr int kKeyHeight = 60;
constexpr int kKeyRadius = 30;
constexpr int kKeyColumns = 4;
constexpr int kKeyRows = 5;
constexpr int kKeyGapX = 9;
constexpr int kKeyGapY = 12;
constexpr int kKeypadX = 174;
constexpr int kKeypadY = 238;
constexpr int kKeypadWidth = 372;
constexpr int kKeypadHeight = kKeyHeight * kKeyRows + kKeyGapY * (kKeyRows - 1);

/* White overlays sampled from the frame.  The function row is lighter than the
 * digit keys and the operator column is brighter still; "=" is solid white. */
constexpr lv_opa_t kFillSoft = 59;
constexpr lv_opa_t kFillNumber = 37;
constexpr lv_opa_t kFillOperator = 76;
constexpr lv_opa_t kPressBoost = 40;

/* Arithmetic limits.  Twelve typed digits keep every result inside the 380px
 * text column once the result font steps down. */
constexpr int kMaxDigits = 12;
constexpr double kValueLimit = 1e13;
constexpr size_t kEntrySize = 20;
constexpr size_t kTextSize = 48;

enum class KeyKind : uint8_t {
  kDigit,
  kClear,
  kSign,
  kPercent,
  kDivide,
  kMultiply,
  kSubtract,
  kAdd,
  kBackspace,
  kDot,
  kEquals,
};

struct KeySpec {
  const char *label;
  KeyKind kind;
  lv_opa_t fill;
  const lv_font_t *font;
  uint32_t color;
};

/* The bundled Inter subsets only cover ASCII plus the LVGL symbol range, so the
 * arithmetic keys use "/", "x" and "-" and the delete key uses the symbol font.
 * (Multiplication and division signs are not part of the generated fonts.) */
const KeySpec kKeys[] = {
    {"AC", KeyKind::kClear, kFillSoft, &lv_font_Inter_18pt_Regular_20,
     BG_COLOR_WHITE},
    {"+/-", KeyKind::kSign, kFillSoft, &lv_font_Inter_18pt_Regular_20,
     BG_COLOR_WHITE},
    {"%", KeyKind::kPercent, kFillSoft, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"/", KeyKind::kDivide, kFillOperator, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"7", KeyKind::kDigit, kFillNumber, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"8", KeyKind::kDigit, kFillNumber, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"9", KeyKind::kDigit, kFillNumber, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"x", KeyKind::kMultiply, kFillOperator, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"4", KeyKind::kDigit, kFillNumber, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"5", KeyKind::kDigit, kFillNumber, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"6", KeyKind::kDigit, kFillNumber, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"-", KeyKind::kSubtract, kFillOperator, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"1", KeyKind::kDigit, kFillNumber, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"2", KeyKind::kDigit, kFillNumber, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"3", KeyKind::kDigit, kFillNumber, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"+", KeyKind::kAdd, kFillOperator, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {LV_SYMBOL_BACKSPACE, KeyKind::kBackspace, kFillNumber,
     &lv_font_Inter_18pt_Regular_24, BG_COLOR_WHITE},
    {"0", KeyKind::kDigit, kFillNumber, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {".", KeyKind::kDot, kFillNumber, &lv_font_Inter_18pt_Regular_24,
     BG_COLOR_WHITE},
    {"=", KeyKind::kEquals, LV_OPA_COVER, &lv_font_Inter_18pt_Regular_24,
     TEXT_COLOR_CALC_EQUAL},
};
constexpr int kKeyCount = static_cast<int>(sizeof(kKeys) / sizeof(kKeys[0]));
static_assert(kKeyCount == kKeyColumns * kKeyRows,
              "the key table must fill the 4x5 keypad");

struct CalcState {
  double value{};           /* committed operand, or the last result */
  char op{};                /* 0, '+', '-', '*', '/' */
  char entry[kEntrySize]{}; /* number being typed, may hold a leading '-' */
  bool typing{};
  bool pending{}; /* an operator is waiting for its right operand */
  bool error{};
  double repeat_rhs{};          /* right operand kept for a repeated "=" */
  char repeat_op{};             /* operation kept for a repeated "=" */
  char equation[kTextSize]{};   /* footer: "156 x 8 = 1,248" */
  char expression[kTextSize]{}; /* line above the result: "156 x 8" */
};

CalcState s_calc;
lv_obj_t *s_expression{};
lv_obj_t *s_result{};
lv_obj_t *s_equation{};

/* ---------------------------- number formatting -------------------------- */

/* Insert thousands separators into the integer part of "[-]digits[.digits]".
 * The fractional part is copied verbatim, so a half-typed "12." stays "12.". */
void groupDigits(const char *raw, char *out, size_t size) {
  if (raw == nullptr || out == nullptr || size < 2)
    return;
  const bool negative = raw[0] == '-';
  const char *body = raw + (negative ? 1 : 0);
  const char *dot = std::strchr(body, '.');
  const size_t integer_length =
      (dot != nullptr) ? static_cast<size_t>(dot - body) : std::strlen(body);
  size_t write = 0;
  if (negative)
    out[write++] = '-';
  for (size_t i = 0; i < integer_length && write + 2 < size; ++i) {
    out[write++] = body[i];
    const size_t remaining = integer_length - i - 1;
    if (remaining > 0 && remaining % 3 == 0)
      out[write++] = ',';
  }
  if (dot != nullptr) {
    for (const char *c = dot; *c != '\0' && write + 2 < size; ++c)
      out[write++] = *c;
  }
  out[write] = '\0';
}

/* Build calculator labels without format strings that combine several
 * variable-length buffers.  GCC's format-truncation analysis cannot infer the
 * tighter runtime limits on those buffers and treats the otherwise harmless
 * snprintf calls as errors under -Werror. */
void appendText(char *out, size_t size, size_t *length, const char *text) {
  if (out == nullptr || length == nullptr || text == nullptr || size == 0)
    return;
  while (*text != '\0' && *length + 1 < size)
    out[(*length)++] = *text++;
  out[*length] = '\0';
}

void appendChar(char *out, size_t size, size_t *length, char value) {
  if (out == nullptr || length == nullptr || size == 0)
    return;
  if (*length + 1 < size)
    out[(*length)++] = value;
  out[*length] = '\0';
}

void composeExpression(char *out, size_t size, const char *lhs, char op,
                       const char *rhs, bool include_rhs) {
  if (out == nullptr || size == 0)
    return;
  out[0] = '\0';
  size_t length = 0;
  appendText(out, size, &length, lhs);
  appendChar(out, size, &length, ' ');
  appendChar(out, size, &length, op);
  if (include_rhs) {
    appendChar(out, size, &length, ' ');
    appendText(out, size, &length, rhs);
  }
}

void composeEquation(char *out, size_t size, const char *expression,
                     const char *result) {
  if (out == nullptr || size == 0)
    return;
  out[0] = '\0';
  size_t length = 0;
  appendText(out, size, &length, expression);
  appendText(out, size, &length, " = ");
  appendText(out, size, &length, result);
}

/* Twelve significant digits hide the binary noise of double arithmetic
 * (0.1 + 0.2 -> "0.3") while keeping every result the keypad can produce. */
void formatValue(double value, char *out, size_t size) {
  if (out == nullptr || size == 0)
    return;
  if (!std::isfinite(value)) {
    std::snprintf(out, size, "Error");
    return;
  }
  if (value == 0.0) {
    std::snprintf(out, size, "0");
    return;
  }
  char raw[32];
  std::snprintf(raw, sizeof(raw), "%.12g", value);
  groupDigits(raw, out, size);
}

/* Keep long results inside the text column by stepping the font down. */
const lv_font_t *resultFont(size_t length) {
  if (length <= 7)
    return &lv_font_Inter_18pt_ExtraBold_64;
  if (length <= 10)
    return &lv_font_Inter_18pt_ExtraBold_48;
  return &lv_font_Inter_18pt_ExtraBold_36;
}

void setLabelText(lv_obj_t *label, const char *text) {
  if (label == nullptr || text == nullptr)
    return;
  if (std::strcmp(lv_label_get_text(label), text) != 0)
    lv_label_set_text(label, text);
}

/* ------------------------------- arithmetic ------------------------------ */

enum class CalcFault : uint8_t { kNone, kDivideByZero, kOverflow };

char opGlyph(char op) { return op == '*' ? 'x' : op; }

double entryValue() {
  return s_calc.entry[0] != '\0' ? std::strtod(s_calc.entry, nullptr) : 0.0;
}

CalcFault compute(double lhs, double rhs, char op, double *result) {
  double value = 0.0;
  switch (op) {
  case '+':
    value = lhs + rhs;
    break;
  case '-':
    value = lhs - rhs;
    break;
  case '*':
    value = lhs * rhs;
    break;
  case '/':
    if (rhs == 0.0)
      return CalcFault::kDivideByZero;
    value = lhs / rhs;
    break;
  default:
    return CalcFault::kOverflow;
  }
  if (!std::isfinite(value) || std::fabs(value) >= kValueLimit)
    return CalcFault::kOverflow;
  *result = value;
  return CalcFault::kNone;
}

void raiseError(const char *message) {
  s_calc.error = true;
  s_calc.typing = false;
  s_calc.pending = false;
  s_calc.op = 0;
  s_calc.expression[0] = '\0';
  std::snprintf(s_calc.equation, sizeof(s_calc.equation), "%s", message);
}

void resetState() { s_calc = CalcState{}; }

/* The frame opens on 156 x 8 = 1,248.  Keep that state until a key is pressed
 * so the page looks like the mock when it is entered. */
void loadFrameState() {
  resetState();
  s_calc.value = 1248.0;
  std::snprintf(s_calc.expression, sizeof(s_calc.expression), "156 x 8");
  std::snprintf(s_calc.equation, sizeof(s_calc.equation), "156 x 8 = 1,248");
}

/* ------------------------------ key handlers ----------------------------- */

/* Clear the history line only when a brand new calculation starts, so the last
 * equation stays visible while the next operand is composed. */
void beginEntry() {
  s_calc.typing = true;
  s_calc.entry[0] = '\0';
  if (!s_calc.pending) {
    s_calc.expression[0] = '\0';
    s_calc.equation[0] = '\0';
    s_calc.repeat_op = 0;
  }
}

int typedDigits(const char *text) {
  int digits = 0;
  for (const char *c = text; *c != '\0'; ++c) {
    if (*c >= '0' && *c <= '9')
      ++digits;
  }
  return digits;
}

void appendDigit(char digit) {
  if (s_calc.error)
    resetState();
  if (!s_calc.typing)
    beginEntry();
  char *integer = s_calc.entry[0] == '-' ? s_calc.entry + 1 : s_calc.entry;
  if (typedDigits(integer) >= kMaxDigits)
    return;
  if (std::strchr(integer, '.') == nullptr && std::strcmp(integer, "0") == 0) {
    integer[0] = digit; /* replace a lone leading zero instead of "07" */
    return;
  }
  const size_t length = std::strlen(s_calc.entry);
  if (length + 2 > sizeof(s_calc.entry))
    return;
  s_calc.entry[length] = digit;
  s_calc.entry[length + 1] = '\0';
}

void appendDot() {
  if (s_calc.error)
    resetState();
  if (!s_calc.typing) {
    beginEntry();
    std::snprintf(s_calc.entry, sizeof(s_calc.entry), "0.");
    return;
  }
  if (std::strchr(s_calc.entry, '.') != nullptr)
    return;
  const size_t length = std::strlen(s_calc.entry);
  if (length + 2 > sizeof(s_calc.entry))
    return;
  s_calc.entry[length] = '.';
  s_calc.entry[length + 1] = '\0';
}

void toggleSign() {
  if (s_calc.error)
    return;
  if (!s_calc.typing) {
    if (s_calc.pending) {
      /* A sign right after an operator starts the right operand as "-0", so
       * the digits that follow build a negative number. */
      s_calc.typing = true;
      std::snprintf(s_calc.entry, sizeof(s_calc.entry), "-0");
      return;
    }
    s_calc.value = -s_calc.value;
    return;
  }
  const size_t length = std::strlen(s_calc.entry);
  if (length == 0)
    return;
  if (s_calc.entry[0] == '-') {
    std::memmove(s_calc.entry, s_calc.entry + 1, length);
    return;
  }
  if (length + 2 > sizeof(s_calc.entry))
    return;
  std::memmove(s_calc.entry + 1, s_calc.entry, length + 1);
  s_calc.entry[0] = '-';
}

/* Pocket calculator percentages: "200 + 10 %" adds ten percent of 200, while a
 * standalone "50 %" is 0.5.  A pending operator still needs its operand, so the
 * key is ignored until one is typed. */
void applyPercent() {
  if (s_calc.error || !s_calc.typing)
    return;
  double value = entryValue() / 100.0;
  if (s_calc.pending && (s_calc.op == '+' || s_calc.op == '-'))
    value *= s_calc.value;
  std::snprintf(s_calc.entry, sizeof(s_calc.entry), "%.12g", value);
}

void backspace() {
  if (s_calc.error) {
    resetState();
    return;
  }
  if (!s_calc.typing)
    return; /* a finished result is not editable */
  size_t length = std::strlen(s_calc.entry);
  if (length == 0)
    return;
  s_calc.entry[--length] = '\0';
  if (length == 0 || (length == 1 && s_calc.entry[0] == '-'))
    s_calc.typing = false;
}

void setOperator(char op) {
  if (s_calc.error)
    return;
  if (s_calc.typing) {
    const double operand = entryValue();
    if (s_calc.pending) {
      double folded = 0.0;
      const CalcFault fault =
          compute(s_calc.value, operand, s_calc.op, &folded);
      if (fault == CalcFault::kDivideByZero) {
        raiseError("Cannot divide by zero");
        return;
      }
      if (fault == CalcFault::kOverflow) {
        raiseError("Result out of range");
        return;
      }
      s_calc.value = folded;
    } else {
      s_calc.value = operand;
    }
    s_calc.typing = false;
  }
  s_calc.op = op;
  s_calc.pending = true;
  s_calc.repeat_op = 0;
  s_calc.expression[0] = '\0';
  s_calc.equation[0] = '\0';
}

void equals() {
  if (s_calc.error)
    return;
  /* A second "=" repeats the last operation ("12.5 + 7.5 =" then "=" gives
   * 27.5).  "5 + =" repeats the left operand instead of using nothing. */
  const char op = s_calc.pending ? s_calc.op : s_calc.repeat_op;
  if (op == 0)
    return;
  const double lhs = s_calc.value;
  const double rhs = s_calc.pending
                         ? (s_calc.typing ? entryValue() : s_calc.value)
                         : s_calc.repeat_rhs;
  double result = 0.0;
  const CalcFault fault = compute(lhs, rhs, op, &result);
  if (fault == CalcFault::kDivideByZero) {
    raiseError("Cannot divide by zero");
    return;
  }
  if (fault == CalcFault::kOverflow) {
    raiseError("Result out of range");
    return;
  }
  char lhs_text[kTextSize];
  char rhs_text[kTextSize];
  char result_text[kTextSize];
  formatValue(lhs, lhs_text, sizeof(lhs_text));
  formatValue(rhs, rhs_text, sizeof(rhs_text));
  formatValue(result, result_text, sizeof(result_text));
  composeExpression(s_calc.expression, sizeof(s_calc.expression), lhs_text,
                    opGlyph(op), rhs_text, true);
  composeEquation(s_calc.equation, sizeof(s_calc.equation),
                  s_calc.expression, result_text);
  s_calc.value = result;
  s_calc.repeat_op = op;
  s_calc.repeat_rhs = rhs;
  s_calc.op = 0;
  s_calc.pending = false;
  s_calc.typing = false;
}

void refresh() {
  char text[kTextSize];
  if (s_calc.error) {
    std::snprintf(text, sizeof(text), "Error");
  } else if (s_calc.typing) {
    groupDigits(s_calc.entry, text, sizeof(text));
  } else {
    formatValue(s_calc.value, text, sizeof(text));
  }
  if (s_result != nullptr) {
    setLabelText(s_result, text);
    const lv_font_t *font = resultFont(std::strlen(text));
    if (lv_obj_get_style_text_font(s_result, LV_PART_MAIN) != font)
      lv_obj_set_style_text_font(s_result, font, 0);
  }

  if (s_expression != nullptr) {
    if (s_calc.pending) {
      char lhs_text[kTextSize];
      formatValue(s_calc.value, lhs_text, sizeof(lhs_text));
      if (s_calc.typing) {
        char rhs_text[kTextSize];
        groupDigits(s_calc.entry, rhs_text, sizeof(rhs_text));
        composeExpression(text, sizeof(text), lhs_text, opGlyph(s_calc.op),
                          rhs_text, true);
      } else {
        composeExpression(text, sizeof(text), lhs_text, opGlyph(s_calc.op),
                          nullptr, false);
      }
    } else {
      std::snprintf(text, sizeof(text), "%s", s_calc.expression);
    }
    setLabelText(s_expression, text);
  }

  if (s_equation != nullptr)
    setLabelText(s_equation, s_calc.equation);
}

void keyClicked(lv_event_t *event) {
  if (lv_event_get_code(event) != LV_EVENT_CLICKED)
    return;
  const auto *key = static_cast<const KeySpec *>(lv_event_get_user_data(event));
  if (key == nullptr)
    return;
  switch (key->kind) {
  case KeyKind::kDigit:
    appendDigit(key->label[0]);
    break;
  case KeyKind::kClear:
    resetState();
    break;
  case KeyKind::kSign:
    toggleSign();
    break;
  case KeyKind::kPercent:
    applyPercent();
    break;
  case KeyKind::kDivide:
    setOperator('/');
    break;
  case KeyKind::kMultiply:
    setOperator('*');
    break;
  case KeyKind::kSubtract:
    setOperator('-');
    break;
  case KeyKind::kAdd:
    setOperator('+');
    break;
  case KeyKind::kBackspace:
    backspace();
    break;
  case KeyKind::kDot:
    appendDot();
    break;
  case KeyKind::kEquals:
    equals();
    break;
  }
  refresh();
}

/* ------------------------------ page widgets ----------------------------- */

lv_obj_t *createKey(lv_obj_t *parent, const KeySpec &spec, int x, int y) {
  lv_obj_t *key = lv_obj_create(parent);
  lv_obj_remove_style_all(key);
  lv_obj_set_pos(key, x, y);
  lv_obj_set_size(key, kKeyWidth, kKeyHeight);
  lv_obj_set_style_radius(key, kKeyRadius, 0);
  lv_obj_set_style_bg_color(key, lv_color_hex(BG_COLOR_WHITE), 0);
  lv_obj_set_style_bg_opa(key, spec.fill, 0);
  if (spec.fill >= LV_OPA_COVER) {
    /* Solid "=" key: dim the surface instead of raising the opacity. */
    lv_obj_set_style_bg_color(key, lv_color_hex(BG_COLOR_CALC_EQUAL_PRESSED),
                              LV_STATE_PRESSED);
  } else {
    const int pressed = static_cast<int>(spec.fill) + kPressBoost;
    lv_obj_set_style_bg_opa(
        key, static_cast<lv_opa_t>(pressed > 255 ? 255 : pressed),
        LV_STATE_PRESSED);
  }
  lv_obj_set_style_border_width(key, 0, 0);
  lv_obj_set_style_pad_all(key, 0, 0);
  lv_obj_set_style_shadow_width(key, 0, 0);
  lv_obj_add_flag(key, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                  LV_OBJ_FLAG_GESTURE_BUBBLE));
  lv_obj_remove_flag(key, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(key, keyClicked, LV_EVENT_CLICKED,
                      const_cast<KeySpec *>(&spec));

  lv_obj_t *label = page_ui_label(key, spec.label, spec.font, spec.color);
  /* Nudge the glyphs up so the ink, not the line box, is optically centred. */
  lv_obj_align(label, LV_ALIGN_CENTER, 0, -2);
  return key;
}

void calcCreate(Page *page) {
  if (page == nullptr || page->root == nullptr)
    return;
  lv_obj_t *root = page->root;
  lv_obj_remove_style_all(root);
  lv_obj_set_size(root, kCanvasSize, kCanvasSize);
  page_ui_init_app(page);

  lv_obj_t *title = page_ui_label(
      root, "Calculator", &lv_font_Inter_18pt_ExtraBold_36, BG_COLOR_WHITE);
  lv_obj_set_pos(title, kTextX, kTitleY);
  lv_obj_set_width(title, kTextWidth);
  lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);

  s_expression =
      page_ui_label(root, "", &lv_font_Inter_18pt_Regular_24, BG_COLOR_WHITE);
  lv_obj_set_pos(s_expression, kTextX, kExprY);
  lv_obj_set_width(s_expression, kTextWidth);
  lv_obj_set_style_text_align(s_expression, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_opa(s_expression, LV_OPA_80, 0);

  s_result = page_ui_label(root, "0", &lv_font_Inter_18pt_ExtraBold_64,
                           BG_COLOR_WHITE);
  lv_obj_set_pos(s_result, kTextX, kResultY);
  lv_obj_set_width(s_result, kTextWidth);
  lv_obj_set_style_text_align(s_result, LV_TEXT_ALIGN_CENTER, 0);

  lv_obj_t *keypad = lv_obj_create(root);
  lv_obj_remove_style_all(keypad);
  lv_obj_set_pos(keypad, kKeypadX, kKeypadY);
  lv_obj_set_size(keypad, kKeypadWidth, kKeypadHeight);
  lv_obj_add_flag(keypad, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_remove_flag(keypad,
                     static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                LV_OBJ_FLAG_SCROLLABLE));
  for (int index = 0; index < kKeyCount; ++index) {
    const int column = index % kKeyColumns;
    const int row = index / kKeyColumns;
    createKey(keypad, kKeys[index], column * (kKeyWidth + kKeyGapX),
              row * (kKeyHeight + kKeyGapY));
  }

  s_equation =
      page_ui_label(root, "", &lv_font_Inter_18pt_Regular_16, BG_COLOR_WHITE);
  lv_obj_set_pos(s_equation, kTextX, kFooterY);
  lv_obj_set_width(s_equation, kTextWidth);
  lv_obj_set_style_text_align(s_equation, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_opa(s_equation, LV_OPA_60, 0);

  loadFrameState();
  refresh();
}

void calcDestroy(Page *) {
  s_expression = nullptr;
  s_result = nullptr;
  s_equation = nullptr;
}

void calcLeave(Page *) { (void)ui_page_destroy(PAGE_CALCULATOR); }
} // namespace
} // namespace factory::ui
extern "C" void calculator_page_register(void) {
  Page p{};
  p.id = PAGE_CALCULATOR;
  p.name = "calculator";
  p.on_create = factory::ui::calcCreate;
  p.on_destroy = factory::ui::calcDestroy;
  p.on_leave = factory::ui::calcLeave;
  p.on_gesture = page_ui_back_gesture;
  (void)ui_page_register(&p);
}
