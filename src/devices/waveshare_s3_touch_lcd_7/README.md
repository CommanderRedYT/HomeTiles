# Waveshare ESP32-S3-Touch-LCD-7

HomeTiles target for the Waveshare ESP32-S3-Touch-LCD-7 (validation-pending):

- ESP32-S3 with 8 MB flash and 8 MB octal PSRAM, confirmed by esptool on the
  reporter's board
- 800x480 RGB565 ST7262 RGB panel
- Uses the Waveshare 10-row bounce buffer and masks the ESP32-S3 driver's
  VSYNC-triggered DMA restart, which can shift frames when its interrupt is late
- GT911 capacitive touch controller
- CH422G I/O expander for panel reset, touch reset and backlight
- No microSD slot, camera or voice support
- A single 6.25 MiB app partition leaves room for the current ~5.1 MB firmware
  and LittleFS, but no second app slot; network OTA is unavailable. Firmware
  updates must be flashed over USB.
- Uses the device-specific `partitions.csv` in this directory. The standard
  project partition table is for 16 MB and larger devices.

## Build and flash from macOS

From the repository root, build and then flash over USB:

```sh
tools/build-waveshare-s3-touch-lcd-7-macos.sh
tools/flash-waveshare-s3-touch-lcd-7-macos.sh --port /dev/cu.wchusbserial...
```

The build helper temporarily applies this board's partition table, selects the
LCD-7 firmware target, checks the app and merged-image sizes, and restores the
shared partition table. The flash helper backs up NVS, then writes the
bootloader, partition table and app separately; it does not flash the merged
image and preserves NVS by default. Add `--erase-nvs` if a fresh NVS is
intended. The backup is saved under `build/lcd7/nvs-backups/`.

## Sources

- Waveshare product repository:
  `waveshareteam/ESP32-S3-Touch-LCD-7`
- Official board configuration:
  `examples/Arduino/libraries/ESP32_Display_Panel/src/board/supported/waveshare/BOARD_WAVESHARE_ESP32_S3_TOUCH_LCD_7.h`
- Board timing: 800x480, RGB565, 16 MHz PCLK, 4/8/8 HSYNC timing and
  4/8/8 VSYNC timing
- Touch I2C: SDA GPIO 8, SCL GPIO 9, interrupt GPIO 4
- CH422G I2C expander controls LCD reset, GT911 reset and backlight
