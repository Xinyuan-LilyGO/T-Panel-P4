# USB MSC SD-card example

This example exposes the SD card through the ESP32-P4 USB OTG port on Standard,
Round, and Rect. All MSC initialization, descriptors, SD ownership, aligned DMA
staging, and cleanup are implemented by the BSP:

```cpp
ESP_ERROR_CHECK(board.initializeUsbMsc());
```

Build with:

```powershell
.\build.ps1 -HardwareVersion standard -Example usb_msc -Action build
```

Insert a formatted SD card, flash the image, and connect the USB OTG/device port
to the computer. The disk appears as `T-Panel-P4 SD Card`. Finish copying and
safely eject the disk before resetting, flashing, unplugging, or removing the
card. Do not access the card locally while USB MSC owns it.

The BSP defaults use USB DMA, a 32768-byte MSC FIFO, and a maximum 40 MHz / four-bit
SDMMC clock when MSC initializes the card. A preinitialized raw card keeps its
existing clock; a locally mounted filesystem prevents MSC startup. Ordinary
`initializeSdCard()` still defaults to 20 MHz.

Configuration and diagnostics are now maintained in the BSP, rather than this
example. See [BSP USB MSC optimization and test procedure](../../../components/bsp/t_panel_p4/README.md#usb-msc-与-sd-卡写入优化)
for the alignment root cause, 0.4 → 3 → 6 → 9 MB/s measurements, lifecycle,
memory cost, and test limitations.

In `menuconfig`:

- **Component config > T-Panel-P4 BSP USB MSC** controls the SD frequency limit
  and optional I/O diagnostics (off by default).
- **Component config > TinyUSB Stack > Mass Storage Class > MSC FIFO size**
  controls `CONFIG_TINYUSB_MSC_BUFSIZE`; use 32768 for the tested configuration.

Existing build directories retain their sdkconfig values. Confirm
`CONFIG_TINYUSB_MODE_DMA=y`, `CONFIG_TINYUSB_MSC_BUFSIZE=32768`, and
`CONFIG_T_PANEL_P4_USB_MSC_SD_FREQUENCY_KHZ=40000` when migrating an old build.
The former `CONFIG_USB_MSC_DIAGNOSTIC_*` example options have been removed.
The BSP uses the existing aligned staging approach without modifying managed
TinyUSB or ESP-IDF sources.
