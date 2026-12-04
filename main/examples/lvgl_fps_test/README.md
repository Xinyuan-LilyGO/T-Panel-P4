# LVGL FPS benchmark

This example runs LVGL 9.5.0's official `lv_demo_benchmark()` on the selected
T-Panel-P4 hardware version. The board selection is compile-time and supports
the 720 x 720 standard/round panels and the 720 x 1440 rect panel, including
their respective display and touch controllers.

The benchmark cycles through the official scenes and shows the current FPS,
render time, CPU usage, and final benchmark summary on the display. The same
per-scene results and all-scenes average are written to the serial monitor.
The BSP's unified touch controller is registered as an LVGL pointer input device, so
interactive benchmark widgets can be operated from the panel. Avoid touching
the display while collecting comparable benchmark results because input
handling and UI interaction can change the measured workload.

LVGL renders directly into the two framebuffers allocated by the ESP-IDF
MIPI-DPI driver. Buffer swaps are synchronized to the display refresh event,
so the flush path performs cache write-back and framebuffer switching without
copying each 48-line block into a separate display buffer.

The benchmark uses RGB888 framebuffers, an RGB888 LVGL display format, and
24-bit panel output on every hardware profile and ESP32-P4 revision. Each
framebuffer uses three bytes per pixel. A compile-time assertion requires
`LV_COLOR_DEPTH=24`, which also selects RGB888 for the benchmark's native RGB
assets. ARGB scenes retain their official alpha-channel assets.

Configure and build from an ESP-IDF 5.5.3 terminal:

```powershell
idf.py -B build/lvgl_fps_test `
    -D T_PANEL_P4_HARDWARE_VERSION=standard `
    -D T_PANEL_P4_EXAMPLE=lvgl_fps_test build
```

Use `standard`, `round`, or `rect` for `T_PANEL_P4_HARDWARE_VERSION` and keep
the build directory separate for each hardware version.

The standard and round BSP profiles provide the ESP-Hosted SDIO defaults for
the onboard ESP32-C5. ESP-Hosted automatically initializes its transport from
a constructor before `app_main()`, even though this benchmark does not connect
to Wi-Fi. If an existing build fails in `slave_c5.cpp` because ESP32-C6 was
selected, build in
a fresh directory to regenerate `sdkconfig` from the corrected BSP defaults.
ESP-IDF preserves saved selections in an existing build's `sdkconfig` when
defaults change. Alternatively, use `menuconfig` to select ESP32-C5 under
Wi-Fi Remote and confirm ESP-Hosted uses ESP32-C5 with the SDIO interface.

Flash and open the serial monitor:

```powershell
idf.py -B build/lvgl_fps_test flash monitor
```

Use the final `All scenes avg.` FPS shown by the official benchmark when
comparing changes. This example uses a 16 ms LVGL refresh period and
performance compiler optimization. FreeRTOS uses a 1000 Hz tick so the LVGL
task can service the 16 ms refresh timer without the 10 ms quantization of the
default 100 Hz tick. The 256 KiB simple-layer buffer reduces the number of
rendering chunks used by translucent layers. Keep these settings unchanged
between comparison runs.

The example defaults select a 24-bit LVGL native color depth, overriding the
hardware profile when necessary. The startup log and benchmark summary report
the framebuffer format, native RGB asset depth, and layer buffer size. Existing
builds need their color-depth selection updated in `menuconfig`, or a fresh
build directory, to apply changes to the defaults. Confirm `framebuffer=RGB888`
and `native RGB assets=24-bit` before comparing runs.

Measure the same scenes before and after tuning. The larger layer buffer
uses more temporary memory and can reduce chunk overhead in opacity scenes;
its actual FPS benefit requires a run on the panel. Keep two software draw
units and the 16 ms refresh period as the initial baseline. PPA can be tested
separately with `CONFIG_LV_USE_PPA=y` and `CONFIG_LV_USE_PPA_IMG=y`, but the
bundled backend is experimental and the factory examples document cache
interaction artifacts. Inspect text and mixed software/PPA drawing as well
as the FPS results before enabling it for a UI.

The default LVGL FreeRTOS CPU percentage needs the task-switch hooks described
in LVGL's FreeRTOS integration guide. This project does not install those
hooks, so a constant 100% CPU reading is not a measurement of both P4 cores.
Use per-scene FPS and render/flush times for these comparisons.

When enabled in the example configuration, the ESP32-P4 PPA backend accelerates
supported opaque fills and RGB images.
LVGL uses its FreeRTOS OS backend with two software draw units so both CPU
cores can render larger invalidated areas in parallel. Compile-time assertions
verify the LVGL version, FreeRTOS backend, draw unit count, and style/font
settings. The current comparison configuration uses a 256 KiB L2 cache with
128-byte cache lines and matching 128-byte LVGL draw buffer alignment. The
benchmark checks the actual DPI framebuffer addresses before registering them
with LVGL and reports the cache line and draw buffer alignment in its summary.
Compare against the RGB888 512 KiB L2 run with Hosted pools disabled, keeping
the same 128-byte cache lines, buffer alignment, and remaining settings fixed.

With 512 KiB L2, less of the shared SRAM remains available for application
heaps. On the round P4 v3.2 board, Hosted's preallocated TX/RX pools exhausted
internal DMA RAM before the startup code could reserve its 32 KiB internal/DMA
pool. The Standard/Round BSP defaults disable `CONFIG_ESP_HOSTED_USE_MEMPOOL` so Hosted allocates
packet buffers on demand instead of reserving idle transport pools. The SDIO
transport and the 32 KiB internal/DMA reserve remain enabled. This setting is
intended for the display benchmark; applications with sustained network traffic
should measure allocation overhead and memory headroom separately.

Update this option in saved build configurations as well as the defaults.
The benchmark reports `Hosted mempool=0` and logs internal free memory, internal
DMA free memory, and the largest DMA block at entry to `app_main()` (after the
reserve succeeds) and after display/LVGL initialization. The current IDF's
PSRAM heap does not advertise `MALLOC_CAP_DMA`, so enabling Hosted's preference
for DMA-capable PSRAM alone falls back to internal RAM.

The earlier 256 KiB result (28 FPS average) used Hosted's preallocated pools
and 64-byte cache lines. The 512 KiB run with pools disabled and 128-byte cache
lines reached 35 FPS average. This 256 KiB rerun keeps pools disabled and
128-byte cache lines/alignment, changing only L2 capacity from the 512 KiB run.
ESP-IDF supports 128-byte cache lines at 256 KiB too, allowing this comparison
without changing the cache line size.

On 2026-12-02, a complete round-panel P4 v3.2 run flashed and captured through
COM241 produced these results. The 512 KiB column is the user's preceding
completed run; both runs use RGB888, 128-byte lines/alignment, and Hosted pools
disabled. These are single-run measurements, not repeated-run averages.

| Measurement | L2 256 KiB | L2 512 KiB |
| --- | ---: | ---: |
| All scenes average FPS | 31 | 35 |
| Average render time (ms) | 29 | 23 |
| Average flush time (ms) | 6 | 7 |
| Containers FPS | 30 | 54 |
| Containers with opa FPS | 24 | 36 |
| Containers with opa_layer FPS | 11 | 18 |
| Containers with scrolling FPS | 18 | 22 |

The 256 KiB run reported 370687 bytes of free internal memory after benchmark
initialization, including 331411 bytes of internal DMA-capable memory with a
294912-byte largest DMA block. These are overlapping capability counts and
must not be added together. They describe the idle Hosted/display benchmark,
not the memory low-water mark under active networking. Reducing L2 from 512 to
256 KiB returns 256 KiB of shared SRAM to the application. The BSP LVGL defaults
provide this 256 KiB cache and 128-byte line/alignment configuration, while the
Standard/Round board defaults disable Hosted pools. The FPS example inherits
these settings for subsequent application/network testing.
The complete captured run is saved locally at
`build/round-fps-l2-256-hosted0-serial.log`.

The example uses a custom partition table with a 4 MiB factory app partition
to fit the benchmark assets and the BSP's ESP-Hosted dependencies.

The object style cache is enabled to reduce repeated style-property lookup in
widget-heavy scenes. The benchmark also uses LVGL's aligned benchmark fonts;
this improves the bundled benchmark text only. Application fonts need to be
generated with suitable bitmap depth, stride, and alignment to receive the
same benefit.

The scrolling scene is primarily a software-rendering workload. Its ARGB8888
avatars, text, rounded widgets, and alpha blending are not all accelerated by
the PPA backend. For an RGB888 application UI, prefer opaque RGB888 images and opaque
row backgrounds, keep fixed headers outside the scrolling container, avoid
shadows and layered opacity on moving rows, and instantiate or reuse only the
visible rows.
