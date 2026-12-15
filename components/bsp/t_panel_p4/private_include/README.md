# BSP 私有头文件 / BSP Private Headers

| 文件 / File                                          | 主要功能                                                                 | Purpose                                                                                                         |
| ---------------------------------------------------- | ------------------------------------------------------------------------ | --------------------------------------------------------------------------------------------------------------- |
| [bsp_private.hpp](bsp_private.hpp)                   | 定义显示面板参数，并声明将 PDL 状态转换为 ESP-IDF 错误码的接口。         | Defines display panel settings and declares a helper for converting PDL status values to ESP-IDF error codes.   |
| [music_config.hpp](music_config.hpp)                 | 定义 PCM 缓冲区容量和写入块大小，计算播放前的预填充字节数。              | Defines the PCM FIFO capacity and write block size, and calculates how many bytes to buffer before playback.    |
| [music_file.hpp](music_file.hpp)                     | 声明音频格式和时长探测接口，以及从 ID3 标签读取封面和歌词的接口。        | Declares functions for detecting audio format and duration and reading cover art and lyrics from ID3 tags.      |
| [music_memory.hpp](music_memory.hpp)                 | 声明每首曲目开始播放前配置 MP3 解码工作区分配策略的接口。                | Declares the function that sets the MP3 decoder memory allocation policy for each track.                        |
| [music_profile.hpp](music_profile.hpp)               | 声明播放性能统计接口，用于记录解码和 FIFO 写入耗时、重置统计并输出报告。 | Declares functions for timing decoding and FIFO writes, resetting counters, and reporting playback performance. |
| [music_resampler.hpp](music_resampler.hpp)           | 使用线性插值对双声道 PCM16 数据升采样，并在音频块之间保留插值状态。      | Upsamples stereo PCM16 audio using linear interpolation and preserves state across audio blocks.                |
| [music_runtime.hpp](music_runtime.hpp)               | 定义播放器和 PCM 输出的运行状态，声明写入任务控制及音频回调接口。        | Defines player and PCM output state, and declares writer task controls and audio callbacks.                     |
| [radiolib_esp_idf_hal.hpp](radiolib_esp_idf_hal.hpp) | 为 RadioLib 适配 ESP-IDF 的 GPIO、中断、定时和 SPI 操作。                | Adapts ESP-IDF GPIO, interrupt, timing, and SPI operations for RadioLib.                                        |
| [usb_msc_io.hpp](usb_msc_io.hpp)                     | 声明 USB 大容量存储（MSC）模式下 SD 卡 I/O 缓冲区的初始化和释放接口。    | Declares functions to initialize and release the SD card I/O buffer for USB mass storage (MSC).                 |
