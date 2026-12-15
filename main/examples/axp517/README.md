# AXP517 基本初始化

通过 BSP 配置并初始化 AXP517，支持 `standard`、`round` 和 `rect` 三种板型。
初始化成功后打印基本配置，每 2 秒打印电池连接状态、电量、电压、充电状态以及
VBUS 连接状态和电压。读取失败时打印错误，下一周期继续尝试。

在 `main.cpp` 中修改以下基本参数，其余电源设置沿用 BSP 默认值：

| 参数 | 示例值 |
| --- | --- |
| 输入限流 | 1500 mA |
| 输入限压 | 4600 mV |
| 充电电压 | 4200 mV |
| 充电电流 | 512 mA |

请根据实际电池和输入电源调整参数。`board.initializePower(config)` 自动准备
共享 I2C 及板型所需的供电依赖。日志读取复用 BSP 持有的 AXP517 驱动。
参见 [BSP 电源配置](../../../components/bsp/t_panel_p4/README_cn.md#电源配置) 和 [PowerConfig 参数定义](../../../components/bsp/t_panel_p4/include/bsp/api/board.hpp)。

构建示例：

```powershell
.\build.ps1 -Example axp517 -HardwareVersion standard -Action build
```

将 `-HardwareVersion` 改为 `round` 或 `rect` 可选择其他板型。烧录并查看日志：

```powershell
.\build.ps1 -Example axp517 -HardwareVersion standard -Action flash-monitor -Port COM7
```
