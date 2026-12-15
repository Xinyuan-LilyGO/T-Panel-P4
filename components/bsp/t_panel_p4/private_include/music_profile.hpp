#pragma once

#include "sdkconfig.h"
#include <cstdint>

#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
#include "music_runtime.hpp"
namespace music_profile
{
    void record_decode(int64_t start);
    void record_fifo(int64_t start);
    void reset();
    void report_pcm(bsp::T_PANEL_P4_BSP_NAMESPACE::MusicRuntime &rt, int64_t now);
}
#endif
