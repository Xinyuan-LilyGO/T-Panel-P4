#pragma once

#include "sdkconfig.h"
#include <cstddef>
#include <cstdint>

namespace music_config
{
    constexpr std::size_t fifo_bytes = CONFIG_T_PANEL_P4_MUSIC_PCM_FIFO_SIZE & ~std::size_t{3};
    constexpr std::size_t chunk_bytes = 4096U;
    constexpr unsigned prefill_ms = CONFIG_T_PANEL_P4_MUSIC_PREFILL_MS;
    static_assert(fifo_bytes > 2 * chunk_bytes);

    constexpr std::size_t prefill_bytes(std::uint32_t bytes_per_second)
    {
        const auto requested = std::size_t(bytes_per_second) * prefill_ms / 1000U;
        const auto limit = fifo_bytes - 2 * chunk_bytes;
        return requested < limit ? requested : limit;
    }
}
