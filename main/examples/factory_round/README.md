# Round factory application

`factory_round` is available only on Round hardware.

`app_main()` initializes the BSP devices through `Board::initialize()`. The
BSP owns power and bus setup, then attempts display, touch, audio, camera, LoRa,
and SD-card initialization in its defined order. A missing card is logged as an
individual failure, while the other devices continue to initialize; file,
recording, and other `/sdcard` features report that the card is unavailable.

Each BSP device reports its own initialization result. A failed camera, LoRa
radio, or SD card does not roll back devices that are already working and does
not prevent later devices from being attempted. The first BSP error is returned
as a summary, and `Board::initializationResults()` exposes every per-device
result for the UI.

After board initialization, the application uses `reconfigureAudio()` to apply
its factory audio settings, including the 48 kHz full-duplex codec setup,
384x MCLK, output volume, microphone gain, DAC reference policy, and DMA sizes.
It then disables audio RX until recording is requested. `Board::initialize()`
also initializes the board-owned ESP32-C5 transport; the application starts
Wi-Fi and Bluetooth operations through the returned `Esp32c5Slave` view.

The startup panel displays all four borders. The Home app grid keeps its scroll
offset in RAM when the page is destroyed and restores it when recreated, so
returning from an app keeps the launching app visible instead of resetting to
the first row. A fresh boot starts at the top of the grid.

While charging, the status bar keeps the segments for the measured battery
level lit and fades the remaining segments toward full, then repeats from that
baseline. Each segment fades over 240 ms, followed by a 300 ms full hold;
40 ms updates use elapsed time. Periodic status samples preserve animation
progress unless the baseline segment count changes. A full battery stays lit;
unplugging or an unavailable gauge reading stops the animation.

Starting a recording temporarily pauses background music. Stopping the memo or
leaving the Record page restores the previous music state; music that was
already paused stays paused, and a failed start also restores it. The Record
screen follows the Figma round layout: the centre button starts, pauses and
resumes the recorder, the stop button saves the memo under `/sdcard/record/`
(pressing it again retries a failed write), and the timer and waveform follow
the live microphone. The queue button is reserved for the recordings list.

Dual-microphone capture disables the ES8389 DAC reference output
(`no_dac_reference = true`) and retains both microphone channels in the cache
and saved stereo WAV files. Cache playback and files under `/sdcard/record/`
mix `(MIC2 - MIC1) / 2` and copy the result to both output channels to correct the
opposite microphone polarity observed in recordings. This also applies when
listening to recordings through headphones. Ordinary music retains stereo
playback. No extra gain or wind-noise filtering is applied.

The camera is initialized at boot but does not stream until the Camera page is
entered. Leaving that page releases camera resources; entering it again uses
the BSP camera API to recreate them. The LoRa page similarly reuses the device
initialized at boot and can release it on exit. Peripheral startup logs report
the board device states and the application connectivity/audio results.

The Camera page keeps the live preview, latest-photo thumbnail, `CAPTURE`, and
`FLIP 180` controls. Flip defaults to enabled and applies to the live preview and
the JPEG pixels saved at capture time. Changing it later does not rotate existing
files; the album displays their stored orientation without applying another flip.
Tap the latest-photo thumbnail to open a paged 3-by-3 album of direct JPG/JPEG
files in `/sdcard/camera`, then tap a tile to enlarge it. The enlarged view offers
`DELETE PHOTO`, followed by a filename confirmation with `CANCEL` and `DELETE`.
Successful deletion returns to the refreshed album; a failure preserves the file
and confirmation so deletion can be retried. Empty, unavailable and unreadable
photo states are explicit. Header back and right swipe both navigate one layer:
delete confirmation -> enlarged photo -> album -> live camera -> Home.

Live preview acquisition, scaling and 180-degree rotation run in a dedicated
FreeRTOS task. Three RGB565 buffers separate the UI front, the latest complete
frame and the producer's writable buffer. A single lock-free atomic mailbox
exchanges ownership and orientation metadata without copying or waiting. The
producer can prepare a new frame while a complete one awaits the UI; a newer
publication replaces only the previous pending frame, never the displayed front.
No frame queue accumulates, and failed writes leave both the front and any ready
frame intact. Preview production pauses in the album and photo views. The sensor
frame-ready semaphore paces successful acquisition, without an additional 40 ms
worker wait or notifications from the UI consumer. Configuration changes and
shutdown wake the worker; paused/failed attempts use bounded notification waits.
The UI's 16 ms timer requests refreshes when a frame is ready. It exchanges the
front exactly once at refresh start, before draw tasks are built, picking up the
latest frame even if it arrived after the timer poll. A ready frame at refresh
completion also requests another refresh. Actual throughput depends on capture,
sampling, memory traffic and display load. The FPS label counts frames taken at
refresh start over one-second windows, not sensor frames or physical panel scans;
it resets on returning to live view and reports zero when no frames arrive.
Resolution labels update on camera entry rather than on every poll.
The 640x360 preview size, 1080p sensor mode, JPEG quality and RGB888 display
framebuffers remain unchanged.

The worker burst-copies each selected 1,920-pixel source row into internal RAM,
then gathers exact nearest-neighbor RGB565 samples into a 640-pixel output row.
The 3:1 loop takes four samples per iteration and handles optional row reversal
without per-pixel divisions or flip branches. Reversing the destination row order
completes 180-degree rotation; output rows copy sequentially to PSRAM. Source and
output rows together need 5,120 internal-RAM bytes. If that allocation fails,
direct gathering needs only the 1,280-byte output row. Other ratios retain exact
quotient/remainder sampling. The three 64-byte-aligned preview buffers use
1,382,400 PSRAM bytes (1,350 KiB), 460,800 bytes (450 KiB) more than the two-buffer
version, plus 3,840 extra internal-RAM bytes for staged source reads. There is no
full staging image or intermediate RGB888 preview. PPA scaling is not used:
its 1/16 increments cannot represent 1/3 exactly. The benefit of staged reads
and scheduling must be measured on hardware; host tests validate pixel accuracy.

A camera-only LVGL draw unit converts the opaque RGB565 preview directly into
the RGB888 display framebuffer with one blocking PPA operation. It waits for
other software writers on that layer and writes back destination rows before
DMA invalidates them, preserving neighboring text and borders. Cache ranges
are rounded out to 64-byte lines within the framebuffer allocation; M2C never
uses the unsupported `UNALIGNED` flag, and cache-sync/PPA errors trigger software
fallback. The CPU fallback matches LVGL's RGB565 color expansion. Unsupported
effects such as transparency/transforms use LVGL's normal renderer. Hardware
channel expansion and cache behavior still require ESP32-P4 validation; the
global experimental PPA renderer remains disabled.

The live image has a camera-only opaque cover-check callback. LVGL 9.5's image
handler otherwise retains the transparent object background's `NOT_COVER`
result, causing each preview update to redraw the screen and translucent preview
panel before overwriting them with the image. For an untransformed, fully opaque,
unmasked RGB565/RGB888 image at its native size, the callback marks only areas
inside the image as covered, so LVGL starts drawing at that image. The preview
decoration and other overlapping objects still render normally. Transparency,
offsets, masks, transforms and unsupported image formats retain normal cover
checks. This changes neither the picture nor the camera/display configuration.

The display port submits the base of the borrowed framebuffer once per refresh.
In DIRECT mode, the driver's cache writeback covers the union of current and
previous dirty row ranges, including all flush callbacks in the refresh. Previous
rows matter because LVGL copies them between its two buffers before rendering.
The first submission, wake/rebound buffers and error recovery flush a full frame.
TE and VSYNC waits remain enabled as configured.

The worker logs produced/sensor frame counts, acquisition wait, sampling/rotation
time and the gap between successful iterations (`avg wait/sample/gap`) every two
seconds. `replaced` counts pending frames superseded by newer complete frames;
these are display-side replacements, not sensor/acquisition failures. Every 32
frames taken, `preview handoff ready avg/max` measures publication-to-UI-take
latency (it excludes physical panel scanout). The draw unit
reports PPA/software conversion-and-blit counts and average duration every 32
operations (`preview convert/blit PPA/SW`). The camera page logs average/maximum
refresh duration plus `avg draw/submit/wait/other`: draw excludes nested submit
and wait time; submit includes TE wait and driver cache writeback; wait measures
LVGL's framebuffer-release wait; other includes layout and DIRECT buffer copies.
The display callback is removed on page destruction. The desktop simulator does
not model PSRAM, CSI/ISP, PPA DMA, TE or VSYNC waits.
Photo acquisition and preview share a frame mutex; capture copies and releases
the sensor frame before encoding or SD I/O. Page exit stops the preview worker
before releasing its buffers or the camera. Pending captures from a closed page
cannot acquire a frame from a newly opened session.

The desktop simulator's `factory_standard_camera_gallery` CTest covers paging,
layered pointer gestures, deletion/cancel/failure/retry, SD-folder changes, decode
failures, orientation, leaving/reopening during decoding, preview throughput and
FPS reset/stall/recovery. Run it with
`ctest --test-dir <simulator-build> -R "^factory_standard_camera_gallery$" --output-on-failure`.
It temporarily replaces and then restores the simulator's camera fixtures; it
does not access the physical camera or SD card.
`factory_standard_camera_preview_buffer` separately exercises the production
triple-buffer exchange with concurrent host threads, including partial/failed
frames, sampling while a complete frame remains ready, latest-frame replacement,
orientation/timestamp metadata, slow consumption and stop/reopen ownership.
`factory_standard_camera_rgb565` compares the production scaling/rotation helper
pixel-for-pixel with the original two-pass algorithm, including 1080p-to-640x360,
both orientations, noninteger ratios, enlargement and buffer boundaries. It also
checks staged and direct oriented row sampling, including unrolled-loop tails,
CPU RGB888 output, all 65,536 RGB565 colors
against LVGL's rounding, odd row sizes, insufficient/invalid buffers, and bounded
cache-line rounding for partial framebuffer rows. It also models alternating
DIRECT buffers to verify that partial writeback retains both current updates and
previous synchronization writes. The gallery test additionally
uses a real RGB888 LVGL display to check camera draw-unit dispatch, clipping,
overlapping software draws, disable/reopen and software fallback for RGB888 and
RGB565 sources. RGB565 fallback pixels are compared with the normal LVGL renderer. It does not
exercise the ESP32-P4's PPA hardware or its cache behavior.
The test also reproduces the redundant background tasks, verifies opaque preview
updates remove them without changing framebuffer pixels or overlapping objects,
and checks that transparency, rotation and offsets restore normal background
drawing with the same output as LVGL's unmodified renderer.
JPEG decode failures also log the file size, decoder offset, I/O error and final
two bytes (a complete JPEG normally ends with `ffd9`) for hardware diagnosis;
this diagnostic does not repair or rewrite existing photos.

The Settings page's `POWER MONITOR` opens a battery dashboard: a charge arc,
percentage and charge/discharge state lead the view, followed by the input-to-device
power path, battery voltage, signed current and power. Battery levels at or below
15% use the warning color. Faults and thermal/input regulation get a separate
status message. `DETAILS +` opens all twelve original diagnostic fields in a
scrollable view with a fixed `BACK TO OVERVIEW` control; the charger action also
stays fixed below the content. Values
refresh every second. Missing batteries and unknown/failed reads clear the gauge
and readings instead of retaining stale data; refresh recovers automatically.

The Settings page's `SD-MSC` panel shows a card silhouette, total capacity in
MiB/GiB, card identity and an access path to either the device or USB export.
`USB MSC ENABLED` means the export is enabled, not that a host has connected.
Local filesystem access, raw card access and unavailable/unknown metadata have
separate states. `DETAILS +` retains all seven original card fields (with binary capacity
correctly labeled MiB), with a fixed
`BACK TO OVERVIEW` action. The MSC control shows both current state and next
action; failed changes preserve the actual state and identify whether enabling
or disabling failed, with the service error shown below.
Card information refreshes on opening and after an MSC action. The panel reports
only total capacity; it does not infer used/free space from card geometry.

The Settings page's `SLEEP` action opens a choice of `LIGHT SLEEP` and
`DEEP SLEEP`, followed by confirmation of the selected mode. Light sleep uses
the board's configured button to wake and resumes the current page. Standard
hardware currently has no default deep-sleep wakeup source; reset is required
to restart after entering deep sleep, as stated in the confirmation dialog.

The Weather app uses the existing ESP32-C5 Wi-Fi connection. On opening the
page, a background task looks up the device's public egress IP through
`https://ipwho.is/?lang=en`, then sends the returned latitude and longitude to
`https://api.open-meteo.com/v1/forecast`. Both services use HTTPS with the ESP-IDF
certificate bundle and require no API key. The location is approximate and
follows the network exit point, including a VPN or proxy when present.

The page displays the city, its local calendar, current conditions, seven daily
high/low forecasts, and the next twelve hourly forecasts. Times use the weather
service's timezone offset without changing the system timezone. Temperatures
are Celsius and wind speed is metres per second. City names use the English
lookup response to match the existing UI fonts. Weather-code icons include
clear night, fog, rain, snow, and thunderstorms.

While the page is open, successful requests refresh every 30 minutes and failed
requests retry after 60 seconds. The header refresh button requests an immediate
update. Requests have a 10-second I/O timeout and responses are limited to 64 KiB.
The last successful result stays in RAM across page changes and failed refreshes;
the status line reports errors and the last observation time. A first-load
failure shows an unavailable state rather than fabricated weather. The cache
does not persist across reboot. Network tasks never access LVGL objects and can
finish safely after the page closes.

The desktop `factory_standard` simulator uses deterministic JSON fixtures and
does not make weather or location network requests. Set `CJSON_SOURCE_DIR` to
the ESP-IDF `components/json/cJSON` directory (or export `IDF_PATH`) when
configuring the simulator. Its smoke test covers response validation, date/time
boundaries, loading and error states, cache recovery, and page lifecycle.
To replay saved API responses for UI inspection, set `SIMULATOR_WEATHER_DATA_DIR`
to a directory containing `location.json` and `forecast.json`, set
`SIMULATOR_TEST_WEATHER_CAPTURE=1`, and run `t_panel_sim --smoke-test`. This
explicit replay mode creates `weather-live` screenshots and performs no network
requests; normal tests continue to use the deterministic fixtures.

The Home grid includes **BLE Radar** at position **#06**, using the
`dottedd_radar_80` icon (Calculator #07, File #08, Set #09).
Opening the page starts active BLE discovery through the existing ESP32-C5 /
NimBLE service, enabling Bluetooth if necessary. Startup runs in a background
task and waits up to five seconds for host synchronization. `PAUSE` retains
the results, `START SCAN` resumes discovery, and `CLEAR` clears the radar.
Leaving the page releases only the radar UI; discovery continues in the
background, including when startup is still pending. Reopening reuses the
running scanner and cached devices. Use `PAUSE` to stop discovery or switch
Bluetooth off in Settings to stop the scanner and controller.

The circular radar shows only devices with a nonblank advertised name. Each
identity has a stable pseudo-random angle; it is not a measured bearing.
Filtered RSSI maps monotonically from -35 dBm near the center to -100 dBm near
the outer ring, clamped beyond those limits. Dots interpolate smoothly when
RSSI changes. Transparent labels use `lv_font_ShareTechMono1_12` for names,
RSSI and estimated distance in metres, with leader lines and automatic
label placement to reduce overlap. Long names use an ellipsis; tapping a dot
or label shows the complete name, RSSI, estimated distance and last-seen age below the radar.
After ten seconds without a report, its dot dims and the label shows `LOST`.
A sweep line animates only while discovery is active; paused dots retain their
positions. The sweep and angles do not indicate physical device locations.
Labels are laid out only when membership changes or a dot moves at least 12
pixels from its last layout position. Candidate positions are bounded; unchanged
text/styles are retained, and moving leader lines invalidate only their old/new
bounds instead of forcing a redraw of the entire radar on each animation tick.
A fixed cache stores up to 20 advertising identities, keyed by address
and address type. Rows retain their identity while devices remain active;
when full, only entries unseen for at least 30 seconds can be replaced. A full
radar offers `CLEAR` to start discovering a different set of devices.
Private addresses that rotate may appear as new identities; without pairing
and identity keys these cannot reliably be merged. Devices do not need to be paired or
connected. Active scanning merges names from advertisements and scan responses,
retains complete names over shortened names, and keeps names when subsequent
reports omit them. Unrelated malformed AD fields do not discard a preceding
valid Local Name field. Devices that omit a Local Name are filtered out and do
not consume cache slots. A name arriving later in a scan response admits the
device; subsequent nameless reports still update its RSSI and last-seen time.
Active scanning cannot guarantee a name or scan response. Devices
that are not advertising cannot be discovered. The current configuration uses
legacy BLE discovery; extended advertisements on coded PHY are not covered.

Bluetooth icons in the status bar and Settings use `CYBER_YELLOW_GREEN` at full
opacity when enabled, including while scanning or connected. Disabled Bluetooth
reduces icon opacity to 21 / 255. Settings overview and details refresh the current scanning
state; discovering a device does not establish a Bluetooth connection.
Status-bar hardware reads run outside the UI lock, so a slow hosted Wi-Fi RPC
does not suspend radar animation. A separate provider mutex drains reads before
sleep teardown, and a generation check discards snapshots from before a pause.

Repeated advertisement reports remain enabled. At most one RSSI observation
per identity every 250 ms contributes to a fast EMA (alpha 0.30) and slow EMA
(alpha 0.08). After five observations, a difference of at least 3 dB reports
`CLOSER` or `AWAY` in the service model; smaller differences are `STABLE`. Initial proximity bands
are `NEAR` (RSSI >= -60 dBm), `MID` (>= -78 dBm), and `FAR`, with 3 dB
hysteresis on subsequent changes. After ten seconds without advertisements,
an actively scanned marker shows `LOST`; rediscovery resets its old signal
history. Distance is estimated from filtered RSSI using
`d = 10^((-59 - RSSI) / 20)` metres (assumed -59 dBm at 1 metre and path-loss
exponent 2), displayed with `~` and one decimal place, with a minimum of 0.1 m.
This generic model is not calibrated to individual transmitters; the error can
be large with obstacles, orientation and different transmit powers. Neither
the estimate nor the random angle provides a measured device position.

The desktop adapter uses deterministic BLE reports and never scans the PC's
radio. Its focused test covers the real signal model plus page startup,
pause/resume, clear, failure/retry, stale reports, background discovery after navigation,
radial movement in both directions with stable angles, selecting devices,
and a full radar with twenty device labels:

```powershell
ctest --test-dir build/simulator/factory_standard-standard-720x720 `
  -R '^factory_standard_ble_radar$' --output-on-failure
```

Build from an exported ESP-IDF shell:

```powershell
.\build.ps1 -HardwareVersion round -Example factory_round -Action build
```
