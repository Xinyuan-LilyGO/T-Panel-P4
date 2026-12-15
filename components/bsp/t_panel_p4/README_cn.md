# T-Panel-P4 板级支持包

[English](README.md) · [示例兼容表](../../../main/examples/README.md) · [Board 接口](include/bsp/api/board.hpp)

三款开发板共用 ESP-IDF 组件 `t_panel_p4`。构建时选定一款板和一个应用，运行时通过 `bsp::Board` 管理外设。**所有命令都在[仓库根目录](../../../)执行**。BSP 目录提供驱动，示例目录提供应用源码，根工程负责将两者编译成固件。

## 选择板型

以实际硬件为准。Standard 和 Round 分辨率相同，但面板驱动、触摸控制器和工厂应用不同。

| 板型与接线说明 | 显示与触摸 | 录音芯片 | 专用外设 | 默认示例 |
| --- | --- | --- | --- | --- |
| [standard](profiles/standard/README.md) | 720 × 720, JD9365 + Jadard | ES8389 | XL9555, ESP32-C5, LR2021 | `factory_standard` |
| [round](profiles/round/README.md) | 720 × 720, JD9365DA + GT911 | ES8389 | XL9555, ESP32-C5, LR2021 | `factory_round` |
| [rect](profiles/rect/README.md) | 720 × 1440, ILI9882 | ES7210 | QMI8658C, QMC6309, DRV2605 | `lcd_touch` |

**`factory_round` 仅限 Round，`factory_standard` 仅限 Standard。** Rect 可用 `audio/aec`、`sensor/qmi8658c`、`sensor/qmc6309` 和 `motor`。`sdio_esp32c5`、`map_view`、`lr2021` 和 `xl9555` 仅适用于 Standard 和 Round。

## 首次构建与烧录

使用 ESP-IDF 5.5.3 或更高版本，建议先用 5.5.3。打开已加载 `export.ps1` 的 PowerShell 终端。目标芯片固定为 `esp32p4`。首次构建需要网络以下载 [BSP 依赖](idf_component.yml) 和示例依赖。

先运行三种板型通用的 [lcd_touch](../../../main/examples/lcd_touch/main.cpp)。将 `$board` 换成实物板型，将 `COM7` 换成实际串口。最后一条命令会烧录并打开串口监视器。

```powershell
idf.py --version
.\build.ps1 -Action list
$board = 'round'
.\build.ps1 -HardwareVersion $board -Example lcd_touch -Action build
.\build.ps1 -HardwareVersion $board -Example lcd_touch -Action flash-monitor -Port COM7
```

屏幕应显示五条色带，串口应打印 `Display ready` 和 `Touch interrupt ready`。触摸屏幕时检查 `x`、`y` 坐标，松手时检查 `Touch released`。按 `Ctrl+]` 退出监视器。

## 切换板型或应用

[build.ps1](../../../build.ps1) 省略 `-HardwareVersion` 时选 Standard，省略 `-Example` 时采用上表的默认示例。`list` 显示所有已发现的应用，兼容性在配置阶段检查。

```powershell
.\build.ps1 -HardwareVersion standard -Action build
.\build.ps1 -HardwareVersion round -Action build
.\build.ps1 -HardwareVersion rect -Action build
.\build.ps1 -HardwareVersion rect -Example audio/aec -Action build
.\build.ps1 -HardwareVersion rect -Example audio/aec -Action menuconfig
```

同一组合可以继续使用 `flash`、`monitor`、`flash-monitor`、`menuconfig` 或 `reconfigure`。`fullclean` 会清空该组合的构建目录，操作前先保存需要保留的配置。

### 直接使用 idf.py

下面的命令与脚本构建 Round 工厂应用等价。使用其他板型时同时替换 `-B` 目录和两个 `-D` 参数。旧变量 `T_PANEL_P4_BOARD` 仍兼容，和新变量同时传入时必须指向同一板型，大小写不敏感。

```powershell
idf.py -B build/round-factory_round -D T_PANEL_P4_HARDWARE_VERSION=round -D T_PANEL_P4_EXAMPLE=factory_round build
idf.py -B build/round-factory_round -p COM7 flash monitor
```

**每个组合使用独立目录。** 脚本将示例路径中的 `/` 换为 `-`，例如 `audio/aec` 对应 `build/rect-audio-aec/`。根工程在目录内保存 `sdkconfig`、`CMakeCache.txt` 和板型标记 `t_panel_p4.example`，切换组合时会拒绝复用旧目录。正常构建生成的 Round 合并镜像为 `build/round-factory_round/T-Panel-P4-round-factory_round-merged.bin`。

使用 VS Code 的 ESP-IDF 构建按钮时，在 [.vscode/settings.json](../../../.vscode/settings.json) 中同时设置 `tPanelP4.hardwareVersion` 和 `tPanelP4.example`。任务菜单使用独立的静态列表，新增示例可直接从命令行构建。

## 接入自己的应用

在 `main/examples/touch_probe/` 创建以下两个文件。这个应用只初始化触摸和它依赖的资源，坐标输出到串口，屏幕保持关闭。

**CMakeLists.txt** 由 [main/CMakeLists.txt](../../../main/CMakeLists.txt) 加载。根工程在构建目录生成 `selected_example/main`，因此源文件路径以 `CMAKE_CURRENT_LIST_DIR` 为基准。公共组件注册由根工程统一处理。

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

[示例发现脚本](../../../cmake/t_panel_p4_examples.cmake) 递归查找带 `CMakeLists.txt` 的目录，跳过 `host_tests` 子树。每级目录以小写字母或数字开头，后续还可使用 `_` 和 `-`。通用示例无需登记。若需外部组件，添加 `idf_component.yml`。示例还可以提供 `sdkconfig.defaults` 和 `Kconfig`。

### 限制示例支持的板型

在示例目录中添加可选的 `example.cmake`。以下是 [factory_round 的声明](../../../main/examples/factory_round/example.cmake)，通用的 `touch_probe` 不需要这段配置。

```cmake
set(EXAMPLE_SUPPORTED_HARDWARE round)
set(EXAMPLE_REQUIRED_FEATURES esp32c5 lora xl9555)
```

两个条件可以单独使用。允许列表中匹配任一板型即可，能力列表中的每一项都必须满足。例如 [motor](../../../main/examples/motor/example.cmake) 仅声明 `drv2605`。在不同板型共用的 C++ 文件中，用 `#if T_PANEL_P4_BSP_IS_RECT` 隔离 Rect 专用调用。另两个宏是 `T_PANEL_P4_BSP_IS_STANDARD` 和 `T_PANEL_P4_BSP_IS_ROUND`。

## 初始化与释放

**按需初始化**适合只用少量外设的应用。前面的 `initializeTouch()` 会准备所需的共享资源。轮询返回 `pdl::Status::busy` 时保留上一次触摸状态，只有成功读到零触点才表示松手。若使用中断，在 ISR 中通知任务，在任务中读取 I²C。

**整板初始化**适合工厂自检。`board.initialize()` 依次尝试电源、显示、触摸、SD 卡、音频和摄像头。Standard 和 Round 随后尝试 LoRa 和 ESP32-C5，Rect 随后尝试两个传感器和马达。失败时保留已经初始化的设备，继续尝试后续设备，并返回首个错误。用以下函数替换上例的 `app_main()` 即可检查每一项。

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

上面的自检打印后立即释放外设。长期运行的应用应让 `board` 存活到最后一次访问结束。`board.devices()` 返回快照，未就绪的指针为 `nullptr`。借用的驱动、面板句柄和帧缓冲由 BSP 管理。释放、重新初始化或轻睡眠恢复后重新获取。

- 先停止访问设备的任务并归还摄像头帧，再串行执行重配置、休眠或释放。重复初始化通常沿用旧配置。音频和摄像头可分别使用 `reconfigureAudio()`、`reconfigureCamera()`。
- `deinitialize()` 遇错会提前返回，请检查结果。它保留电源控制器和共享 I²C。需要关闭 AXP517 测量和检测功能时另行调用 `deinitializePower()`。
- `enterLightSleep()` 需要已初始化的电源。`enterDeepSleep()` 成功后不返回。若没有配置唤醒源，需复位或重新上电，参见 [deep_sleep_baseline](../../../main/examples/deep_sleep_baseline/README.md)。

## 常用外设

### 电源配置

`board.initializePower()` 准备共享 I²C 和 AXP517。自定义充电参数时，使用 `bsp::T_PANEL_P4_BSP_NAMESPACE::PowerConfig`，先核对电池规格。默认充电目标为 4200 mV、512 mA，实际值受芯片步进限制。`deinitializePower()` 不会停止充电，需要停止时先调用 `setChargerEnabled(false)`。参见 [AXP517 示例](../../../main/examples/axp517/main.cpp)。

### 显示和触摸

`initializeDisplay()` 默认使用两个 RGB888 帧缓冲和 24 位面板输出。用 `bsp::Board::displayWidth` 和 `displayHeight` 计算尺寸。先向 `displayPanel()` 提交第一帧，再调用 `setBacklightBrightness(100)`。`in_color_format` 必须匹配实际像素数据。面向早期 P4 芯片的构建还要求输入和输出格式一致。参考 [LCD 绘制](../../../main/examples/lcd_touch/main.cpp) 和 [LVGL 触摸](../../../main/examples/lvgl_lcd_touch/main.cpp)。

### 摄像头

[OV2710 示例](../../../main/examples/camera/main.cpp) 使用 CSI 和 ISP。先调用 `initializeCamera()`，再调用 `startCameraStreaming()`。每次 `acquireCameraFrame(frame)` 成功后，等 CPU、PPA 等消费者处理完 `frame.data` 的 `frame.size` 个字节，再调用 `releaseCameraFrame(frame.data)`。停止时先归还所有帧，再调用 `stopCameraStreaming()` 和 `deinitializeCamera()`。默认 1080p、25 FPS、RGB565 的三个采集缓冲约占 11.9 MiB PSRAM。

### 音频和录音

三种板型均用 ES8389 播放，默认 48 kHz、16 位、双声道。`initializeAudio()` 后，先调用 `setAudioOutputEnabled(true)`，用 `writeAudio()` 写纯 PCM。正常结束时停止写入，调用 `drainAudio()` 后关闭输出。取消或失败时直接关闭输出。参见 [WAV 播放](../../../main/examples/audio/play_wav/main.cpp) 和 [SD 音乐](../../../main/examples/audio/play_sd_mp3/main.cpp)。

Rect 的 [AEC 示例](../../../main/examples/audio/aec/main.cpp) 同时开启 `enable_capture` 和 `enable_aec_reference`。此时 `readAudio()` 按 MIC1、MIC2、MIC3 回采输出三个 16 位采样，每帧 6 字节。播放仍为双声道。BSP 提供同步参考信号，应用负责回声消除。

### SD 卡和 USB MSC

**本地 FAT 文件系统和 USB 主机只能由一方占用 SD 卡。** [SD 示例](../../../main/examples/sd/main.cpp) 通过 `initializeSdCard()` 挂载 `/sdcard`。[USB MSC 示例](../../../main/examples/usb_msc/main.cpp) 在 `sdkconfig.defaults` 中启用 `CONFIG_TINYUSB_MSC_ENABLED=y`。

1. 停止音乐、录音及文件访问，关闭文件，再调用 `deinitializeSdCard()` 释放本地挂载。
2. 调用 `initializeUsbMsc()`，等待电脑识别磁盘。此时不要访问 `/sdcard`。
3. 在电脑上安全弹出磁盘，调用 `deinitializeUsbMsc()`，再用 `initializeSdCard()` 恢复本地访问。

MSC 自动创建的原始卡随 MSC 释放，应用预先创建的原始卡仍由应用管理。排查速度时先单独运行 `usb_msc`，核对协商频率和 DMA 连续内存，再打开 `CONFIG_T_PANEL_P4_USB_MSC_DIAGNOSTICS`。默认本地访问上限 20 MHz，MSC 自动建卡上限 40 MHz。比较同一张卡和文件，每次只改一个参数。

### 板型专用外设

Standard 和 Round 使用 `initializeEsp32c5()` 和 `esp32c5()` 访问 [ESP-Hosted 从机](../../../main/examples/sdio_esp32c5/main.cpp)。仓库提供[对应的 C5 固件](../../../firmware/slave-c5/esp32c5_slave_2.12.13.bin)。[LR2021](../../../main/examples/lr2021/main.cpp) 使用 `initializeLora()`。Rect 使用 `initializeSensors()` 初始化两个传感器，或单独初始化 [QMI8658C](../../../main/examples/sensor/qmi8658c/main.cpp) 和 [QMC6309](../../../main/examples/sensor/qmc6309/main.cpp)。[马达](../../../main/examples/motor/main.cpp) 的实时驱动没有自动超时，结束时调用 `stopMotor()`。

## 板型如何参与构建

1. [配置入口](../../../cmake/t_panel_p4_config.cmake) 将板型名转成小写，读取 [profiles.cmake](profiles/profiles.cmake) 和对应的 `profiles/<board>/hardware.cmake`。每份配置定义固定编号、默认示例和 `T_PANEL_P4_FEATURES`，再根据所选示例的要求做校验。
2. [根工程](../../../CMakeLists.txt) 设置环境变量 `T_PANEL_P4_BSP_PROFILE`。ESP-IDF 在独立进程中扫描组件，[BSP 构建文件](CMakeLists.txt) 据此选择驱动源文件，[组件清单](idf_component.yml) 按板型选择依赖。脚本开启 Component Manager。Standard 和 Round 引入 ESP-Hosted、Wi-Fi Remote 和 RadioLib，Rect 排除这些板载外设的依赖。
3. 根工程向 C/C++ 传入整数宏 `T_PANEL_P4_HARDWARE_VERSION`，Standard 为 1、Rect 为 2、Round 为 3。[hardware.hpp](include/bsp/hardware.hpp) 选择命名空间。引用 [pins.hpp](include/bsp/pins/pins.hpp) 后，通过 `bsp::pins::touchInterrupt` 等常量读取接线。
4. SDK 默认值依次来自板型的 `sdkconfig.defaults`、板型的 `sdkconfig.lvgl.defaults` 和示例的 `sdkconfig.defaults`。仅当示例清单中含有 `lvgl/lvgl:` 时加载第二层。后面的默认值可覆盖前面的默认值。已保存的 `sdkconfig` 优先，修改默认文件后请用 `menuconfig` 核对或使用新目录。音频和 USB 选项见 [Kconfig](Kconfig)。

### 排查构建问题

| 现象 | 检查方法 |
| --- | --- |
| `Unknown example` | 运行 `.\build.ps1 -Action list`，核对相对目录和 `CMakeLists.txt`。 |
| `requires 'round' hardware` 或缺少外设 | 对照实物和示例的 `example.cmake`，选择兼容组合。 |
| `Build directory is configured for` | 更换 `-B` 目录，保留原目录中的配置。 |
| 只修改默认配置后行为未变 | 查看当前构建目录的 `sdkconfig`，用相同板型和示例打开 `menuconfig`。 |

维护板型时同步检查 [profiles](profiles/)、[引脚](include/bsp/pins/)、[驱动](src/)、依赖清单以及示例声明。修改兼容性规则后，更新[测试脚本](../../../tools/test_build_config.ps1)中的预期，在仓库根目录运行 `.\tools\test_build_config.ps1`。此检查仅需 PowerShell 和 CMake，覆盖板型组合、默认值、路径和旧参数。固件编译和实板测试需另行执行。
