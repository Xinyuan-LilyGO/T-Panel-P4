#pragma once

#include "sdkconfig.h"

#if CONFIG_T_PANEL_P4_MUSIC_MP3_INTERNAL_RAM
namespace music_memory
{
    void prepare_track(bool mp3);
}
#endif
