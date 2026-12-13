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
assert.equal(profile.flashSize, 16 * 1024 * 1024);
assert.equal(profile.siliconVariant, 'default');
assert.equal(profile.rxVariant, 'native-s3');
assert.equal(profile.installer.status, 'validation-pending');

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
assert.match(driver, /LittleFS\.begin\(true, "\/littlefs", 10, "spiffs"\)/);

const sketch = read('sketch.yaml');
assert.match(sketch, /waveshare_s3_touch_lcd_7:/);
assert.match(sketch, /waveshare_s3_touch_lcd_7:[\s\S]*?FlashSize=16M[\s\S]*?PSRAM=opi/);

console.log('Waveshare ESP32-S3-Touch-LCD-7 profile contract: PASS');
