# T-Panel-P4 Board Support Package

[简体中文](README_cn.md) · [Example compatibility](../../../main/examples/README.md) · [Board API](include/bsp/api/board.hpp)

All three boards use the `t_panel_p4` ESP-IDF component. Choose one board and one application at build time, then use `bsp::Board` to manage peripherals at runtime. **Run all commands from the [repository root](../../../)**. The root project combines the BSP drivers and the selected example into one firmware image.

## Choose a board

Match the profile to the physical board. Standard and Round share a resolution but use different panel drivers, touch controllers and factory applications.

| Profile and wiring | Display and touch | Capture | Board-specific devices | Default example |
| --- | --- | --- | --- | --- |
| [standard](profiles/standard/README.md) | 720 × 720, JD9365 + Jadard | ES8389 | XL9555, ESP32-C5, LR2021 | `factory_standard` |
| [round](profiles/round/README.md) | 720 × 720, JD9365DA + GT911 | ES8389 | XL9555, ESP32-C5, LR2021 | `factory_round` |
| [rect](profiles/rect/README.md) | 720 × 1440, ILI9882 | ES7210 | QMI8658C, QMC6309, DRV2605 | `lcd_touch` |

**`factory_round` requires Round. `factory_standard` requires Standard.** Rect supports `audio/aec`, `sensor/qmi8658c`, `sensor/qmc6309` and `motor`. Only Standard and Round support `sdio_esp32c5`, `map_view`, `lr2021` and `xl9555`.

## First build and flash

Use ESP-IDF 5.5.3 or later. Start with 5.5.3 for a known build environment. Open a PowerShell terminal with the matching `export.ps1` loaded. All boards target `esp32p4`. The first build needs network access to fetch [BSP dependencies](idf_component.yml) and the example's dependencies.

Start with [lcd_touch](../../../main/examples/lcd_touch/main.cpp), which runs on all three boards. Set `$board` to your profile and replace `COM7` with your serial port. The last command flashes the board and opens the serial monitor.

```powershell
idf.py --version
.\build.ps1 -Action list
$board = 'round'
.\build.ps1 -HardwareVersion $board -Example lcd_touch -Action build
.\build.ps1 -HardwareVersion $board -Example lcd_touch -Action flash-monitor -Port COM7
```

Expect five color bars and the messages `Display ready` and `Touch interrupt ready`. Touch the screen to check the reported `x` and `y` coordinates. Look for `Touch released` when you lift your finger. Press `Ctrl+]` to leave the monitor.

## Switch boards or applications

[build.ps1](../../../build.ps1) selects Standard when you omit `-HardwareVersion`. Omitting `-Example` selects the default in the table. The `list` action shows all discovered applications. CMake checks compatibility during configuration.

```powershell
.\build.ps1 -HardwareVersion standard -Action build
.\build.ps1 -HardwareVersion round -Action build
.\build.ps1 -HardwareVersion rect -Action build
.\build.ps1 -HardwareVersion rect -Example audio/aec -Action build
.\build.ps1 -HardwareVersion rect -Example audio/aec -Action menuconfig
```

Use `flash`, `monitor`, `flash-monitor`, `menuconfig` or `reconfigure` with the same board and example. The `fullclean` action clears that build directory. Save any configuration you need before running it.

### Using idf.py directly

These commands build the Round factory application. When switching boards, update the `-B` directory and both `-D` arguments together. The legacy `T_PANEL_P4_BOARD` option is still accepted. If you pass both board options, their values must match after conversion to lowercase.

```powershell
idf.py -B build/round-factory_round -D T_PANEL_P4_HARDWARE_VERSION=round -D T_PANEL_P4_EXAMPLE=factory_round build
idf.py -B build/round-factory_round -p COM7 flash monitor
```

**Keep a separate build directory for each pair.** The script replaces `/` with `-` in the example path, so `audio/aec` on Rect uses `build/rect-audio-aec/`. Each directory holds its own `sdkconfig`, `CMakeCache.txt` and `t_panel_p4.example` marker. The project rejects a different pair in the same directory. A normal Round factory build produces `build/round-factory_round/T-Panel-P4-round-factory_round-merged.bin`.

For the VS Code ESP-IDF build button, set both `tPanelP4.hardwareVersion` and `tPanelP4.example` in [.vscode/settings.json](../../../.vscode/settings.json). The task menu has a separate static list. You can build new examples from the command line immediately.

## Add your own application

Create the following two files under `main/examples/touch_probe/`. This application initializes touch and its prerequisites, logs coordinates to the serial port and leaves the display off.

**CMakeLists.txt** is a fragment loaded by [main/CMakeLists.txt](../../../main/CMakeLists.txt). The project generates `selected_example/main` in the build directory and registers the component there. Resolve sources relative to `CMAKE_CURRENT_LIST_DIR`.

```cmake
list(APPEND EXAMPLE_SRCS "${CMAKE_CURRENT_LIST_DIR}/main.cpp")
list(APPEND EXAMPLE_PRIV_REQUIRES t_panel_p4 freertos log)
```

**main.cpp**

```cpp
#include <bsp/api/board.hpp>
#include <esp_err.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static bsp::Board board;

extern "C" void app_main()
{
    ESP_ERROR_CHECK(board.initializeTouch());
    auto *touch = board.touchController();
    ESP_ERROR_CHECK(touch ? ESP_OK : ESP_ERR_INVALID_STATE);

    bool pressed = false;
    for (;;) {
        bsp::TouchData report{};
        const auto status = touch->readTouchData(report);
        if (pdl::isOk(status)) {
            if (report.finger_count > 0) {
                const auto &p = report.points[0];
                ESP_LOGI("probe", "x=%u y=%u", unsigned(p.x), unsigned(p.y));
            } else if (pressed) {
                ESP_LOGI("probe", "released");
            }
            pressed = report.finger_count > 0;
        } else if (status != pdl::Status::busy) {
            ESP_LOGW("probe", "%s", pdl::statusName(status));
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
```

```powershell
.\build.ps1 -HardwareVersion rect -Example touch_probe -Action build
```

[Example discovery](../../../cmake/t_panel_p4_examples.cmake) finds directories containing `CMakeLists.txt` recursively and skips `host_tests` subtrees. Start each path segment with a lowercase letter or digit. Subsequent characters can also include `_` and `-`. Common examples need no registration. Add `idf_component.yml` for managed dependencies and optionally provide `sdkconfig.defaults` and `Kconfig`.

### Restrict an example to compatible boards

Place an optional `example.cmake` beside the example's `CMakeLists.txt`. This is the [factory_round declaration](../../../main/examples/factory_round/example.cmake). Leave it out for the portable `touch_probe` example.

```cmake
set(EXAMPLE_SUPPORTED_HARDWARE round)
set(EXAMPLE_REQUIRED_FEATURES esp32c5 lora xl9555)
```

Both conditions are optional. Any listed board can match, but the board must provide every required feature. For example, [motor](../../../main/examples/motor/example.cmake) requires only `drv2605`. In portable C++ code, guard Rect-only calls with `#if T_PANEL_P4_BSP_IS_RECT`. The other macros are `T_PANEL_P4_BSP_IS_STANDARD` and `T_PANEL_P4_BSP_IS_ROUND`.

## Initialization and teardown

**Initialize individual peripherals** when your application needs only a few devices. In the example above, `initializeTouch()` prepares the shared resources it needs. Keep the previous touch state on `pdl::Status::busy`. A successful report with zero contacts indicates release. If using interrupts, notify a task from the ISR and read I²C in the task.

**Initialize the whole board** for a factory test. `board.initialize()` attempts power, display, touch, SD card, audio and camera in order. Standard and Round then attempt LoRa and ESP32-C5. Rect attempts both sensors and the motor. The BSP keeps successful devices available, continues after failures and returns the first error. Replace `app_main()` above with this function to inspect each result.

```cpp
extern "C" void app_main()
{
    const esp_err_t first = board.initialize();
    std::size_t count = 0;
    const auto &results = board.initializationResults(count);
    for (std::size_t i = 0; i < count; ++i) {
        ESP_LOGI("check", "%s = %s", results[i].name,
                 esp_err_to_name(results[i].error));
    }
    if (first != ESP_OK) {
        ESP_LOGW("check", "First error = %s", esp_err_to_name(first));
    }
    ESP_ERROR_CHECK(board.deinitialize());
}
```

The diagnostic releases devices after printing the results. In a running application, keep `board` alive for the lifetime of all users. `board.devices()` returns a snapshot with `nullptr` for unavailable devices. The BSP owns the drivers, panel handles and framebuffers. Reacquire borrowed resources after teardown, reinitialization or light sleep.

- Stop tasks using the peripheral and release camera frames before reconfiguration, sleep or teardown. Serialize these operations. Repeated initialization generally keeps existing settings. Audio and camera support `reconfigureAudio()` and `reconfigureCamera()`.
- Check the result of `deinitialize()`. It returns early on error and leaves the power controller and shared I²C bus available. Call `deinitializePower()` separately to disable AXP517 measurements and detection.
- `enterLightSleep()` requires initialized power. Successful `enterDeepSleep()` never returns. Without a wake source, reset or power-cycle the board. See [deep_sleep_baseline](../../../main/examples/deep_sleep_baseline/README.md).

## Peripheral recipes

### Power

`board.initializePower()` prepares the shared I²C bus and AXP517. Check the battery specifications before passing custom settings in `bsp::T_PANEL_P4_BSP_NAMESPACE::PowerConfig`. The default charge targets are 4200 mV and 512 mA, subject to chip quantization. Charging continues after `deinitializePower()`. To stop charging, call `setChargerEnabled(false)` first. See the [AXP517 example](../../../main/examples/axp517/main.cpp).

### Display and touch

`initializeDisplay()` defaults to two RGB888 framebuffers and 24-bit panel output. Use `bsp::Board::displayWidth` and `displayHeight` for dimensions. Submit the first frame to `displayPanel()` before calling `setBacklightBrightness(100)`. Match `in_color_format` to your pixel data. Builds targeting earlier P4 revisions also require matching input and output formats. See [LCD drawing](../../../main/examples/lcd_touch/main.cpp) and [LVGL touch](../../../main/examples/lvgl_lcd_touch/main.cpp).

### Camera

The [OV2710 example](../../../main/examples/camera/main.cpp) uses CSI and ISP. Call `initializeCamera()` followed by `startCameraStreaming()`. After each successful `acquireCameraFrame(frame)`, let all consumers, including the CPU and PPA, finish reading `frame.size` bytes from `frame.data`. Then call `releaseCameraFrame(frame.data)`. Return all frames before `stopCameraStreaming()` and `deinitializeCamera()`. The three default 1080p RGB565 buffers at 25 FPS use about 11.9 MiB of PSRAM.

### Audio and recording

All boards play audio through the ES8389. Defaults are 48 kHz, 16-bit stereo. After `initializeAudio()`, call `setAudioOutputEnabled(true)` before writing raw PCM with `writeAudio()`. For a normal stop, finish writing, call `drainAudio()` and disable output. Disable output immediately on cancellation or error. See [WAV playback](../../../main/examples/audio/play_wav/main.cpp) and [SD music](../../../main/examples/audio/play_sd_mp3/main.cpp).

The Rect [AEC example](../../../main/examples/audio/aec/main.cpp) sets both `enable_capture` and `enable_aec_reference`. Then `readAudio()` returns three interleaved 16-bit samples per frame, MIC1, MIC2 and the MIC3 playback reference. Read multiples of six bytes. Playback remains stereo. The BSP supplies the synchronized reference and the application performs echo cancellation.

### SD card and USB MSC

**Only one owner may access the card at a time.** The [SD example](../../../main/examples/sd/main.cpp) mounts `/sdcard` with `initializeSdCard()`. The [USB MSC example](../../../main/examples/usb_msc/main.cpp) enables `CONFIG_TINYUSB_MSC_ENABLED=y` in `sdkconfig.defaults`.

1. Stop music, recording and file access. Close files and call `deinitializeSdCard()` to release the local mount.
2. Call `initializeUsbMsc()` and wait for the host to recognize the disk. Keep local users off `/sdcard`.
3. Safely eject the disk on the host. Call `deinitializeUsbMsc()` and then `initializeSdCard()` to restore local access.

MSC releases a raw card it created. The application retains ownership of any raw card it prepared earlier. For throughput issues, run `usb_msc` alone, check the negotiated clock and contiguous DMA memory, then enable `CONFIG_T_PANEL_P4_USB_MSC_DIAGNOSTICS`. Default clock limits are 20 MHz for local access and 40 MHz for a card initialized by MSC. Compare the same card and file while changing one setting at a time.

### Board-specific devices

Standard and Round use `initializeEsp32c5()` and `esp32c5()` to access the [ESP-Hosted coprocessor](../../../main/examples/sdio_esp32c5/main.cpp). The repository includes [matching C5 firmware](../../../firmware/slave-c5/esp32c5_slave_2.12.13.bin). Use `initializeLora()` for [LR2021](../../../main/examples/lr2021/main.cpp). On Rect, call `initializeSensors()` for both sensors or initialize [QMI8658C](../../../main/examples/sensor/qmi8658c/main.cpp) and [QMC6309](../../../main/examples/sensor/qmc6309/main.cpp) separately. Real-time [motor](../../../main/examples/motor/main.cpp) drive has no automatic timeout. Call `stopMotor()` when finished.

## How board selection affects the build

1. The [configuration entry point](../../../cmake/t_panel_p4_config.cmake) normalizes the board name to lowercase and loads [profiles.cmake](profiles/profiles.cmake) and `profiles/<board>/hardware.cmake`. Each profile defines a fixed ID, a default example and `T_PANEL_P4_FEATURES`. CMake checks these against the selected example.
2. The [root project](../../../CMakeLists.txt) exports `T_PANEL_P4_BSP_PROFILE` for ESP-IDF's separate component discovery process. The [BSP build file](CMakeLists.txt) selects driver sources and the [component manifest](idf_component.yml) selects managed dependencies. The build script enables Component Manager. Standard and Round include ESP-Hosted, Wi-Fi Remote and RadioLib. Rect excludes those dependencies.
3. The root project defines `T_PANEL_P4_HARDWARE_VERSION` for C/C++ as 1 for Standard, 2 for Rect and 3 for Round. [hardware.hpp](include/bsp/hardware.hpp) selects the namespace. Include [pins.hpp](include/bsp/pins/pins.hpp) to read wiring constants such as `bsp::pins::touchInterrupt`.
4. The build loads the board's `sdkconfig.defaults`, the board's `sdkconfig.lvgl.defaults` and the example's `sdkconfig.defaults` in that order. The second file applies only when the example manifest contains `lvgl/lvgl:`. Later defaults can override earlier ones. Saved `sdkconfig` values take precedence. Use `menuconfig` or a fresh directory to check changes. See [Kconfig](Kconfig) for audio and USB options.

### Troubleshooting

| Symptom | What to check |
| --- | --- |
| `Unknown example` | Run `.\build.ps1 -Action list` and check the relative path and `CMakeLists.txt`. |
| `requires 'round' hardware` or a missing peripheral | Match the physical board to the constraints in the example's `example.cmake`. |
| `Build directory is configured for` | Choose a different `-B` directory to preserve the previous configuration. |
| An edit to defaults has no effect | Inspect `sdkconfig` in the active build directory. Run `menuconfig` for that board and example. |

When maintaining a board, check its [profile](profiles/), [pins](include/bsp/pins/), [drivers](src/), dependency rules and example declarations together. After changing compatibility rules, update the [test expectations](../../../tools/test_build_config.ps1) and run `.\tools\test_build_config.ps1` from the repository root. This PowerShell and CMake check covers board combinations, defaults, paths and legacy options. Verify firmware builds and hardware behavior separately.
