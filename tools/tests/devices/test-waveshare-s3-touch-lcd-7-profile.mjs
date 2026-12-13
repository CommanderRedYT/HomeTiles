import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { getBuildProfile } from '../../device-catalog.js';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../../..');
const read = file => fs.readFileSync(path.join(root, file), 'utf8').replace(/\r\n/g, '\n');

const define = 'DEVICE_WAVESHARE_S3_TOUCH_LCD_7';
const key = 'waveshare_s3_touch_lcd_7';
const profile = getBuildProfile(key);
const driver = read('src/devices/waveshare_s3_touch_lcd_7/device_waveshare_s3_touch_lcd_7.cpp');
const header = read('src/devices/waveshare_s3_touch_lcd_7/device_waveshare_s3_touch_lcd_7.h');

assert.equal(profile.define, define);
assert.equal(profile.chipFamily, 'ESP32-S3');
assert.equal(profile.flashSize, 8 * 1024 * 1024);
assert.equal(profile.appPartitionSize, 0x640000);
assert.equal(profile.otaSupported, false);
assert.equal(profile.siliconVariant, 'default');
assert.equal(profile.rxVariant, 'native-s3');
assert.equal(profile.installer.status, 'validation-pending');
assert.match(read('src/devices/waveshare_s3_touch_lcd_7/hardware_io_profile.h'),
  /Device::kNoHardwareIoProfile/);

assert.match(read('src/devices/device_select.h'), new RegExp(`// #define ${define}`));
assert.match(read('src/devices/active_device.h'),
  new RegExp(`${define}\\)\\n#include "src/devices/waveshare_s3_touch_lcd_7/device_waveshare_s3_touch_lcd_7.h"`));
assert.match(read('src/core/firmware/firmware_metadata.cpp'),
  new RegExp(`#elif defined\\(${define}\\)\\n#define FW_META_TARGET_DEVICE_KEY "${key}"`));

for (const marker of [
  '"waveshare_s3_touch_lcd_7"',
  '"Waveshare ESP32-S3-Touch-LCD-7"',
  '800,\n    480,\n    5,\n    4,',
]) {
  assert.ok(header.includes(marker), `Header marker missing: ${marker}`);
}

assert.match(driver, /constexpr int16_t kScreenWidth = 800;/);
assert.match(driver, /constexpr int16_t kScreenHeight = 480;/);
assert.match(driver, /constexpr int8_t kPanelPclk = 7;/);
assert.match(driver, /constexpr int8_t kPanelDe = 5;/);
assert.match(driver, /constexpr int8_t kPanelHsync = 46;/);
assert.match(driver, /constexpr int8_t kPanelVsync = 3;/);
assert.match(driver, /constexpr uint32_t kPanelPclkHz = 16 \* 1000 \* 1000;/);
assert.match(driver, /constexpr int8_t kTouchSda = 8;/);
assert.match(driver, /constexpr int8_t kTouchScl = 9;/);
assert.match(driver, /constexpr int8_t kTouchInt = 4;/);
assert.match(driver, /kExpanderWriteSet = 0x24/);
assert.match(driver, /kExpanderWriteIo = 0x38/);
assert.match(driver, /kTouchStatusRegister = 0x814E;/);
assert.match(driver, /kTouchPointRegister = 0x8150;/);
assert.match(driver, /config\.timings\.flags\.pclk_active_neg = true;/);
assert.match(driver, /config\.hsync_gpio_num = kPanelHsync;/);
assert.match(driver, /config\.vsync_gpio_num = kPanelVsync;/);
assert.match(driver, /config\.num_fbs = 2;/);
assert.match(driver, /kPanelBounceBufferRows = 10/);
assert.match(driver, /callbacks\.on_frame_buf_complete = onFrameComplete/);
assert.match(driver, /maskVsyncInterrupt\(\);/);
assert.match(driver, /lcd_ll_enable_interrupt\(&LCD_CAM, LCD_LL_EVENT_RGB, false\)/);
assert.match(driver, /waitForFrameCompletions\(frame_start, 3/);
assert.doesNotMatch(driver, /callbacks\.on_vsync/);
assert.match(driver, /esp_lcd_panel_draw_bitmap\(\s*g_panel, 0, 0, kScreenWidth, kScreenHeight/);
assert.match(driver, /LittleFS\.begin\(true, "\/littlefs", 10, "spiffs"\)/);
assert.match(read('src/core/firmware/github_update.cpp'),
  /#if defined\(DEVICE_WAVESHARE_S3_TOUCH_LCD_7\)\s+error_out = "no next OTA partition";/);
assert.match(read('src/web/server/handlers/web_admin_ota.cpp'),
  /#if defined\(DEVICE_WAVESHARE_S3_TOUCH_LCD_7\)\s+g_ota_upload_state\.error = "OTA begin failed: no next OTA partition";/);
assert.match(read('tools/build-firmware-local.ps1'),
  /src\/devices\/waveshare_s3_touch_lcd_7\/partitions\.csv/);
assert.match(read('.github/workflows/firmware.yml'),
  /src\/devices\/waveshare_s3_touch_lcd_7\/partitions\.csv/);
const macBuild = read('tools/build-waveshare-s3-touch-lcd-7-macos.sh');
assert.match(macBuild, /HOMETILES_CI_TARGET -DDEVICE_WAVESHARE_S3_TOUCH_LCD_7/);
assert.match(macBuild, /app_partition_size=\$\(\(0x640000\)\)/);
const macFlash = read('tools/flash-waveshare-s3-touch-lcd-7-macos.sh');
assert.match(macFlash, /read_flash "\$nvs_offset" "\$nvs_size"/);
assert.match(macFlash, /--erase-nvs/);
assert.match(macFlash, /0x8000 "\$partitions_bin" \\\n\s+0x10000 "\$app_bin"/);
assert.doesNotMatch(macFlash, /HomeTiles\.ino\.merged\.bin/);

const sketch = read('sketch.yaml');
assert.match(sketch, /waveshare_s3_touch_lcd_7:/);
assert.match(sketch, /waveshare_s3_touch_lcd_7:[\s\S]*?FlashSize=8M[\s\S]*?PSRAM=opi/);

const partitions = read('src/devices/waveshare_s3_touch_lcd_7/partitions.csv')
  .split(/\r?\n/).filter(line => line.trim() && !line.trim().startsWith('#'))
  .map(line => line.split(',').map(value => value.trim()));
assert.deepEqual(partitions.map(row => row.slice(0, 5)), [
  ['nvs', 'data', 'nvs', '0x9000', '0x5000'],
  ['factory', 'app', 'factory', '0x10000', '0x640000'],
  ['spiffs', 'data', 'spiffs', '0x650000', '0x1A0000'],
  ['coredump', 'data', 'coredump', '0x7F0000', '0x10000'],
]);
assert.equal(partitions.some(row => row[0] === 'app0' || row[0] === 'app1'), false,
  '8 MB flash cannot hold two firmware-sized OTA slots');
assert.equal(0x7F0000 + 0x10000, profile.flashSize, 'partition table ends at the physical flash boundary');
assert.equal(partitions.find(row => row[0] === 'factory')[4], '0x640000');

console.log('Waveshare ESP32-S3-Touch-LCD-7 profile contract: PASS');
