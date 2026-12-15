#pragma once

#include <bsp/api/board.hpp>

namespace bsp::T_PANEL_P4_BSP_NAMESPACE
{
    esp_err_t probe_file(const char *path, MusicProbe &probe);
    esp_err_t read_id3_metadata(const char *path, std::vector<std::uint8_t> *cover,
                                std::string *lyrics);
}
