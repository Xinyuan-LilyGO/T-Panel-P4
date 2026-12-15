#pragma once

#include <esp_err.h>

namespace bsp::t_panel_p4_round {
class Board;
}

namespace factory::ui {
[[nodiscard]] esp_err_t
initializeRoundLvgl(bsp::t_panel_p4_round::Board &board);
// Called from the shutdown worker before releasing touch/display resources.
void prepareRoundLvglPowerDown(bool stop_display);
void resumeRoundLvglDisplay();
} // namespace factory::ui
