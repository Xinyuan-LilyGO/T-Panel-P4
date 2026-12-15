# T-Panel-P4 示例

示例统一依赖 `components/bsp/t_panel_p4`，应用入口为 `<bsp/api/board.hpp>` 和
`bsp::Board`，引脚从 `<bsp/pins/pins.hpp>` 的 `bsp::pins` 读取。
通过 `-HardwareVersion` 选择硬件，BSP 自动选择显示、触摸、音频输入和供电路径。
构建方法及资源生命周期见 [BSP 说明](../../components/bsp/t_panel_p4/README_cn.md)。

| 示例                 | standard | round | rect  | 功能                                    |
| -------------------- | :------: | :---: | :---: | --------------------------------------- |
| `axp517`             |    ✓     |   ✓   |   ✓   | AXP517 基本电源配置与初始化             |
| `xl9555`             |    ✓     |   ✓   |   —   | IO 扩展器测试                           |
| `lcd_touch`          |    ✓     |   ✓   |   ✓   | RGB888 色条与触摸中断                   |
| `lvgl_lcd_touch`     |    ✓     |   ✓   |   ✓   | RGB565 LVGL 触摸坐标                    |
| `lvgl_fps_test`      |    ✓     |   ✓   |   ✓   | LVGL 性能测试                           |
| `camera`             |    ✓     |   ✓   |   ✓   | OV2710、ISP 与按屏幕比例裁剪的 PPA 预览 |
| [`sensor/qmi8658c`](sensor/qmi8658c/README.md) | — | — | ✓ | 六轴 IMU 加速度、角速度和温度轮询 |
| [`sensor/qmc6309`](sensor/qmc6309/README.md) | — | — | ✓ | 三轴磁场、原始计数和溢出检查 |
| [`motor`](motor/README.md) | — | — | ✓ | DRV2605 内置效果、序列及 RTP 驱动 |
| `audio/loopback`     |    ✓     |   ✓   |   ✓   | 双麦克风 PCM 回环                       |
| [`audio/aec`](audio/aec/README.md) | — | — | ✓ | MIC3 参考消回声及处理前后录音对比 |
| `audio/play_wav`     |    ✓     |   ✓   |   ✓   | 内嵌 WAV 的 PCM 播放                    |
| `audio/play_sd_mp3`  |    ✓     |   ✓   |   ✓   | SD 音乐扫描、循环播放和按键切歌         |
| `sd`                 |    ✓     |   ✓   |   ✓   | SD 卡文件读写                           |
| `usb_msc`            |    ✓     |   ✓   |   ✓   | SD 卡作为 USB 大容量存储                |
| `lr2021`             |    ✓     |   ✓   |   —   | LoRa 发包                               |
| `sdio_esp32c5`       |    ✓     |   ✓   |   —   | ESP32-C5 连接、Wi-Fi 与时间同步         |
| `factory_standard`   |    ✓     |   —   |   —   | Standard 工厂 UI                        |
| [`factory_round`](factory_round/README.md) | — | ✓ | — | Round 专用 720×720 圆形工厂 UI |
| [`deep_sleep_baseline`](deep_sleep_baseline/README.md) | ✓ | ✓ | ✓ | 电源初始化与深度睡眠基线测试 |

表中表示支持的硬件组合；运行结果仍需在对应实板上验证。Rect 没有 XL9555、
LR2021 和 ESP32-C5，构建配置会拒绝不支持的组合。

使用 `build.ps1` 省略 `-Example`，或首次配置 CMake 时省略 `T_PANEL_P4_EXAMPLE`，
Standard 默认构建 `factory_standard`，Round 默认构建 `factory_round`，Rect 默认构建 `lcd_touch`。

在已执行 ESP-IDF 5.5.3 `export.ps1` 的 PowerShell 中，从工程根目录运行：

```powershell
.\build.ps1 -HardwareVersion standard -Example lcd_touch -Action build
.\build.ps1 -HardwareVersion round -Example factory_round -Action build
.\build.ps1 -HardwareVersion rect -Example camera -Action build
.\build.ps1 -HardwareVersion rect -Example camera -Action flash-monitor -Port COM7
```

输出位于 `build/<hardware>-<example>`，示例名中的 `/` 替换为 `-`，例如
`build/round-audio-play_wav`。每个硬件和示例组合使用独立目录。

## 发现示例与检查配置

CMake 和 `build.ps1` 递归查找 `main/examples` 下含 `CMakeLists.txt` 的目录，
跳过 `host_tests` 及其子目录。目录名使用小写英文字母、数字、下划线或短横线，
每级以字母或数字开头。新增、删除或重命名示例后，下次 Ninja 构建会刷新候选列表。
VS Code 的 `tasks.json` 下拉选项仍单独维护。

在工程根目录运行以下命令，只需要 PowerShell 和 CMake。

```powershell
# 列出全部固件示例，包括其他板型的专用示例
.\build.ps1 -Action list

# 逐项检查三个板型的示例兼容性、默认值、路径和旧板型参数
.\tools\test_build_config.ps1
```

配置测试独立运行，不编译固件。新增的示例默认按三种板型通用来测试。
若新增或调整硬件限制，请同步更新测试脚本中的 `$restricted` 预期表。

## 声明示例的硬件要求

通用示例无需额外文件。有硬件要求时，在示例的 `CMakeLists.txt` 旁添加
`example.cmake`。例如 [factory_round](factory_round/example.cmake) 限定板型并声明所需外设。

```cmake
set(EXAMPLE_SUPPORTED_HARDWARE round)
set(EXAMPLE_REQUIRED_FEATURES esp32c5 lora xl9555)
```

两项均可省略。板型列表中任一项匹配即可，所列外设则必须全部具备。
仅依赖外设时可参考 [motor](motor/example.cmake)。能力名称来自
[BSP 板型目录](../../components/bsp/t_panel_p4/profiles/) 中各自的 `hardware.cmake`。
示例的源文件和组件依赖仍在 `CMakeLists.txt` 和 `idf_component.yml` 中维护。

## 使用 BSP 的约定

- 按需调用 `initializePower()`、`initializeDisplay(config)`、
  `initializeTouch(config)`、`initializeAudio(config)` 等接口，BSP 会准备依赖资源。
- `DisplayConfig` 默认 RGB888 输入、24-bit 面板输出、两个帧缓冲。
  LVGL/PPA 生成 RGB565 数据时必须显式设置 `in_color_format = LCD_COLOR_FMT_RGB565`。
  输入格式决定缓冲区字节数，面板输出位深独立配置。
- 使用 `displayPanel()`、`touchController()` 和 `devices()` 获取借用资源。
  BSP 负责释放；反初始化、重新配置或 light sleep 后应重新获取。
- 普通触摸读取统一使用 `bsp::TouchData`。`pdl::Status::busy` 表示没有新报告，
  保留上一次状态；成功读到零触点才表示松手。芯片专用诊断使用 `native()`。
- `writeAudio()` 接受原始 PCM，不能直接传入 WAV 文件头。音频格式与
  `AudioConfig` 保持一致。直接播放前启用 `setAudioOutputEnabled(true)`；
  正常结束后先 `drainAudio()`，再关闭输出，取消或出错时直接关闭输出。
- Standard/Round 使用 ES8389 录放音；Rect 使用 ES8389 播放、ES7210 采集。
  录音增益、静音和音量使用 Board API，由 BSP 选择实际芯片。
- SD 文件系统访问和 USB MSC 互斥。切换所有者前停止文件访问并释放当前模式。
- 休眠或重新配置前停止应用的外设读写任务；BSP 之外创建的 I2C 设备也要先释放。
