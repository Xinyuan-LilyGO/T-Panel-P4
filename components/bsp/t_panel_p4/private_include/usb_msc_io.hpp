#pragma once

#include <esp_err.h>
#include <sdmmc_cmd.h>

namespace bsp::detail
{
    // TinyUSB's SDMMC backend is global. Only one MSC card can own this buffer.
    esp_err_t initializeUsbMscIo(sdmmc_card_t *card);
    // Call after the USB task and MSC storage/driver have stopped successfully.
    void deinitializeUsbMscIo(sdmmc_card_t *card);
}
