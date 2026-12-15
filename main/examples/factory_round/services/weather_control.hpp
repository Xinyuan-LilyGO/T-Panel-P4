#pragma once
#include "weather_model.hpp"

namespace weather {
enum class State { Idle, Loading, Ready, Failed };
struct Status {
    State state{State::Idle};
    bool has_data{};
    uint32_t revision{}, data_revision{};
    char message[80]{};
    Snapshot data{};
};
// These functions are safe to call from the LVGL thread. All I/O is in a worker.
bool refresh(bool force = false);
void read(Status &status);

// Transport boundary shared by the firmware and the deterministic desktop tests.
bool fetch(Snapshot &snapshot, char *error, size_t error_size);
} // namespace weather
