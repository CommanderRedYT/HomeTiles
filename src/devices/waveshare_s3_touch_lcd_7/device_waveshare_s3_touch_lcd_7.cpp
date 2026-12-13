#include "src/devices/device_select.h"

#if defined(DEVICE_WAVESHARE_S3_TOUCH_LCD_7)

#include <Arduino.h>
#include <LittleFS.h>
#include <Wire.h>
#include <esp_cache.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <esp_private/periph_ctrl.h>
#include <freertos/FreeRTOS.h>
#include <hal/lcd_ll.h>

#include <cstring>

namespace DeviceWaveshareS3TouchLCD7 {

namespace {

// ---------------------------------------------------------------------------
// Board facts (measured on the hardware, see README.md)
// ---------------------------------------------------------------------------

constexpr int16_t kScreenWidth = 800;
constexpr int16_t kScreenHeight = 480;

// The ST7262 RGB panel uses the official Waveshare 16 MHz timing.
constexpr int8_t kPanelPclk = 7;
constexpr int8_t kPanelDe = 5;
constexpr int8_t kPanelHsync = 46;
constexpr int8_t kPanelVsync = 3;
constexpr size_t kPanelBounceBufferRows = 10;
constexpr uint32_t kPanelHorizontalTotal = kScreenWidth + 4 + 8 + 8;
constexpr uint32_t kPanelVerticalTotal = kScreenHeight + 4 + 8 + 8;

// The RGB bus carries B3..B7, G2..G7 and R3..R7 on sixteen lines.
constexpr int8_t kPanelData[16] = {14, 38, 18, 17, 10, 39, 0, 45,
                                   48, 47, 21, 1, 2, 42, 41, 40};

// The official board configuration uses a 16 MHz RGB pixel clock.
constexpr uint32_t kPanelPclkHz = 16 * 1000 * 1000;

constexpr int8_t kTouchSda = 8;
constexpr int8_t kTouchScl = 9;
constexpr int8_t kTouchInt = 4;
constexpr uint32_t kTouchFrequency = 400000;
constexpr uint8_t kTouchAddressPrimary = 0x5D;
constexpr uint8_t kTouchAddressAlternate = 0x14;
// The board uses the GT911 capacitive touch controller.
constexpr uint16_t kTouchProductIdRegister = 0x8140;
constexpr uint16_t kTouchStatusRegister = 0x814E;
// The point block starts with the coordinates, the track id comes later.
constexpr uint16_t kTouchPointRegister = 0x8150;
// A held point survives the polls between two controller frames. Real I2C
// errors release it after this many consecutive failures.
constexpr uint8_t kTouchErrorReleaseThreshold = 16;


esp_lcd_panel_handle_t g_panel = nullptr;
uint16_t* g_framebuffer = nullptr;
uint16_t* g_framebuffers[2] = {nullptr, nullptr};
// The buffer the panel is scanning right now. The UI is drawn into the other
// one and the panel switches over at the frame boundary, so a redraw never
// tears: the panel always reads a finished picture.
uint8_t g_displayedBuffer = 0;
// The area the last frame changed. The next frame copies it from the shown
// buffer into the drawn one, so the drawn buffer is a complete picture
// without copying the whole screen every frame.
int32_t g_damageX0 = 0;
int32_t g_damageY0 = 0;
int32_t g_damageX1 = -1;
int32_t g_damageY1 = -1;
int32_t g_previousX0 = 0;
int32_t g_previousY0 = 0;
int32_t g_previousX1 = -1;
int32_t g_previousY1 = -1;
bool g_frameOpen = false;
bool g_display_ready = false;
bool g_touch_ready = false;
bool g_littlefs_ready = false;
volatile uint32_t g_frame_complete_count = 0;

uint8_t g_rotation = 0;
uint8_t g_brightness = 160;
uint8_t g_applied_brightness = 0;
bool g_backlight_ready = false;
constexpr uint8_t kExpanderWriteSet = 0x24;
constexpr uint8_t kExpanderWriteIo = 0x38;
constexpr uint8_t kExpanderBacklightBit = 1U << 2;
constexpr uint8_t kExpanderTouchResetBit = 1U << 1;
constexpr uint8_t kExpanderLcdResetBit = 1U << 3;
uint8_t g_expander_outputs = kExpanderTouchResetBit | kExpanderLcdResetBit;

uint8_t g_touch_address = 0;
bool g_touch_active = false;
int16_t g_touch_x = 0;
int16_t g_touch_y = 0;
uint8_t g_touch_error_streak = 0;

uint16_t g_storage_write_depth = 0;
uint8_t g_storage_restore_brightness = 0;
bool g_storage_blackout_active = false;

bool IRAM_ATTR onFrameComplete(
    esp_lcd_panel_handle_t panel,
    const esp_lcd_rgb_panel_event_data_t* event_data, void* user_ctx) {
  (void)panel;
  (void)event_data;
  (void)user_ctx;
  ++g_frame_complete_count;
  return false;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

void applyBrightness(uint8_t value) {
  g_brightness = value;
  if (!g_backlight_ready) return;
  if (value > 0) g_expander_outputs |= kExpanderBacklightBit;
  else g_expander_outputs &= ~kExpanderBacklightBit;
  Wire.beginTransmission(kExpanderWriteSet);
  Wire.write(0x01);
  Wire.endTransmission();
  Wire.beginTransmission(kExpanderWriteIo);
  Wire.write(g_expander_outputs);
  Wire.endTransmission();
  g_applied_brightness = value;
}

void backlightInit() {
  Wire.beginTransmission(kExpanderWriteSet);
  Wire.write(0x01);
  Wire.endTransmission();
  g_backlight_ready = true;
  applyBrightness(g_brightness);
}

void maskVsyncInterrupt() {
  PERIPH_RCC_ATOMIC() {
    lcd_ll_enable_interrupt(&LCD_CAM, LCD_LL_EVENT_RGB, false);
    lcd_ll_clear_interrupt_status(&LCD_CAM, LCD_LL_EVENT_RGB);
  }
}

bool waitForFrameCompletions(uint32_t start, uint32_t count,
                             uint32_t timeout_ms) {
  const uint32_t started_ms = millis();
  while (static_cast<uint32_t>(g_frame_complete_count - start) < count &&
         millis() - started_ms < timeout_ms) {
    delay(1);
  }
  return static_cast<uint32_t>(g_frame_complete_count - start) >= count;
}

// The CPU cache holds the framebuffer writes, but the LCD reads the buffer
// from memory. Push the dirty lines out. The rows of the framebuffer are not
// contiguous, so a part of a row has to be synced on its own; a band that
// covers the full width is one continuous block and needs fewer calls. The
// write back runs without interrupts, so it is split into parts: a long
// uninterruptible window starves the panel's interrupt and the picture
// starts to jitter under load.
void syncRegion(uint16_t* buffer, int32_t x, int32_t y, int32_t w, int32_t h) {
  if (!buffer || w <= 0 || h <= 0) return;
  constexpr int32_t kMaxRowsPerSync = 16;
  if (x <= 0 && w >= kScreenWidth) {
    for (int32_t row = y; row < y + h; row += kMaxRowsPerSync) {
      const int32_t rows = (y + h - row) < kMaxRowsPerSync
                               ? (y + h - row)
                               : kMaxRowsPerSync;
      uint16_t* first = buffer + static_cast<size_t>(row) * kScreenWidth;
      esp_cache_msync(first,
                      static_cast<size_t>(rows) * kScreenWidth * sizeof(uint16_t),
                      ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                          ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    }
    return;
  }
  for (int32_t row = y; row < y + h; ++row) {
    uint16_t* line = buffer + static_cast<size_t>(row) * kScreenWidth + x;
    esp_cache_msync(line, static_cast<size_t>(w) * sizeof(uint16_t),
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                        ESP_CACHE_MSYNC_FLAG_UNALIGNED);
  }
}

void syncRegion(int32_t x, int32_t y, int32_t w, int32_t h) {
  syncRegion(g_framebuffer, x, y, w, h);
}

// The start of a new frame: the drawn buffer is brought up to date with the
// picture on the glass before the first band is written into it.
void beginFrame() {
  const uint8_t drawn = g_displayedBuffer == 0 ? 1 : 0;
  g_framebuffer = g_framebuffers[drawn];
  if (!g_framebuffer) return;
  // The drawn buffer starts as a copy of the picture on the glass, so the
  // areas that this frame does not change keep their content.
  if (g_framebuffers[g_displayedBuffer]) {
    memcpy(g_framebuffer, g_framebuffers[g_displayedBuffer],
           static_cast<size_t>(kScreenWidth) * kScreenHeight * sizeof(uint16_t));
    syncRegion(g_framebuffer, 0, 0, kScreenWidth, kScreenHeight);
  }
  g_frameOpen = true;
}

bool writeTouchRegister(uint16_t reg, uint8_t value) {
  if (!g_touch_address) return false;
  Wire.beginTransmission(g_touch_address);
  Wire.write(static_cast<uint8_t>(reg >> 8));
  Wire.write(static_cast<uint8_t>(reg & 0xFF));
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

bool readTouchRegisters(uint16_t reg, uint8_t* data, size_t len) {
  if (!g_touch_address || !data || len == 0 || len > 32) return false;
  Wire.beginTransmission(g_touch_address);
  Wire.write(static_cast<uint8_t>(reg >> 8));
  Wire.write(static_cast<uint8_t>(reg & 0xFF));
  if (Wire.endTransmission(false) != 0) return false;
  const size_t received =
      Wire.requestFrom(static_cast<int>(g_touch_address), static_cast<int>(len));
  if (received != len) {
    while (Wire.available()) Wire.read();
    return false;
  }
  for (size_t i = 0; i < len; ++i) data[i] = Wire.read();
  return true;
}

bool initTouch() {
  if (g_touch_ready) return true;
  Wire.begin(kTouchSda, kTouchScl, kTouchFrequency);
  for (uint8_t address : {kTouchAddressPrimary, kTouchAddressAlternate}) {
    Wire.beginTransmission(address);
    if (Wire.endTransmission() != 0) continue;
    g_touch_address = address;
    break;
  }
  if (!g_touch_address) {
    Serial.println("[Device/Waveshare S3 LCD 7] Touch controller not found");
    return false;
  }

  // The CH422G expander holds the GT911 reset line low during startup.
  pinMode(kTouchInt, OUTPUT);
  digitalWrite(kTouchInt, LOW);
  g_expander_outputs &= ~kExpanderTouchResetBit;
  Wire.beginTransmission(kExpanderWriteSet);
  Wire.write(0x01);
  Wire.endTransmission();
  Wire.beginTransmission(kExpanderWriteIo);
  Wire.write(g_expander_outputs);
  Wire.endTransmission();
  delay(100);
  g_expander_outputs |= kExpanderTouchResetBit;
  Wire.beginTransmission(kExpanderWriteIo);
  Wire.write(g_expander_outputs);
  Wire.endTransmission();
  pinMode(kTouchInt, INPUT);
  delay(120);

  uint8_t id[4] = {0, 0, 0, 0};
  readTouchRegisters(kTouchProductIdRegister, id, sizeof(id));
  Serial.printf("[Device/Waveshare S3 LCD 7] Touch controller at 0x%02X, id=%c%c%c%c\n",
                g_touch_address, id[0], id[1], id[2], id[3]);
  g_touch_ready = true;
  return true;
}

bool initDisplay() {
  Wire.begin(kTouchSda, kTouchScl, kTouchFrequency);
  Wire.beginTransmission(kExpanderWriteSet);
  Wire.write(0x01);
  Wire.endTransmission();
  g_expander_outputs &= ~kExpanderLcdResetBit;
  Wire.beginTransmission(kExpanderWriteIo);
  Wire.write(g_expander_outputs);
  Wire.endTransmission();
  delay(100);
  g_expander_outputs |= kExpanderLcdResetBit;
  Wire.beginTransmission(kExpanderWriteIo);
  Wire.write(g_expander_outputs);
  Wire.endTransmission();
  delay(100);

  esp_lcd_rgb_panel_config_t config{};
  config.clk_src = LCD_CLK_SRC_DEFAULT;
  config.timings.pclk_hz = kPanelPclkHz;
  config.timings.h_res = kScreenWidth;
  config.timings.v_res = kScreenHeight;
  config.timings.hsync_pulse_width = 4;
  config.timings.hsync_back_porch = 8;
  config.timings.hsync_front_porch = 8;
  config.timings.vsync_pulse_width = 4;
  config.timings.vsync_back_porch = 8;
  config.timings.vsync_front_porch = 8;
  config.timings.flags.pclk_active_neg = true;
  config.data_width = 16;
  config.bits_per_pixel = 16;
  // Two framebuffers in PSRAM and a bounce buffer in DRAM: the ESP32-S3 in
  // this SDK build has no PSRAM XIP and 32-byte cache lines, so a DMA that
  // reads the PSRAM framebuffer directly loses its sync under load. The
  // driver copies every line into the bounce buffer and invalidates the CPU
  // cache while it does so. The second framebuffer lets the UI be drawn into
  // the buffer the panel does not read, so a redraw never tears.
  config.num_fbs = 2;
  config.bounce_buffer_size_px = kScreenWidth * kPanelBounceBufferRows;
  config.flags.bb_invalidate_cache = true;
  config.flags.double_fb = true;
  config.hsync_gpio_num = kPanelHsync;
  config.vsync_gpio_num = kPanelVsync;
  config.de_gpio_num = kPanelDe;
  config.pclk_gpio_num = kPanelPclk;
  config.disp_gpio_num = GPIO_NUM_NC;
  for (int i = 0; i < 16; ++i) config.data_gpio_nums[i] = kPanelData[i];
  config.flags.fb_in_psram = true;
  config.flags.no_fb = false;

  esp_err_t err = esp_lcd_new_rgb_panel(&config, &g_panel);
  if (err != ESP_OK) {
    Serial.printf("[Device/Waveshare S3 LCD 7] RGB panel failed: %s\n",
                  esp_err_to_name(err));
    return false;
  }
  esp_lcd_rgb_panel_event_callbacks_t callbacks{};
  callbacks.on_frame_buf_complete = onFrameComplete;
  err = esp_lcd_rgb_panel_register_event_callbacks(g_panel, &callbacks, nullptr);
  if (err != ESP_OK) {
    Serial.printf(
        "[Device/Waveshare S3 LCD 7] Frame callback registration failed: %s\n",
        esp_err_to_name(err));
    return false;
  }
  err = esp_lcd_panel_reset(g_panel);
  if (err != ESP_OK) return false;
  err = esp_lcd_panel_init(g_panel);
  if (err != ESP_OK) {
    Serial.printf("[Device/Waveshare S3 LCD 7] RGB panel init failed: %s\n",
                  esp_err_to_name(err));
    return false;
  }
  // Arduino-ESP32 3.3.7 enables CONFIG_LCD_RGB_RESTART_IN_VSYNC. On S3, the
  // driver's late VSYNC restart can shift a frame horizontally; other S3 RGB
  // profiles mask this interrupt and rely on the continuous GDMA stream.
  maskVsyncInterrupt();
  // The panel keeps two framebuffers: the one it scans and the one the UI is
  // drawn into. Asking for more than the driver allocated writes out of
  // bounds.
  void* fb0 = nullptr;
  void* fb1 = nullptr;
  err = esp_lcd_rgb_panel_get_frame_buffer(g_panel, 2, &fb0, &fb1);
  if (err != ESP_OK || fb0 == nullptr || fb1 == nullptr) {
    Serial.printf("[Device/Waveshare S3 LCD 7] No framebuffer: %s\n",
                  esp_err_to_name(err));
    return false;
  }
  g_framebuffers[0] = static_cast<uint16_t*>(fb0);
  g_framebuffers[1] = static_cast<uint16_t*>(fb1);
  g_displayedBuffer = 0;
  // The panel scans the first buffer, the UI is drawn into the second one.
  g_framebuffer = g_framebuffers[1];
  memset(g_framebuffers[0], 0,
         static_cast<size_t>(kScreenWidth) * kScreenHeight * sizeof(uint16_t));
  memset(g_framebuffers[1], 0,
         static_cast<size_t>(kScreenWidth) * kScreenHeight * sizeof(uint16_t));
  syncRegion(g_framebuffers[0], 0, 0, kScreenWidth, kScreenHeight);
  syncRegion(g_framebuffers[1], 0, 0, kScreenWidth, kScreenHeight);
  g_display_ready = true;
  Serial.printf("[Device/Waveshare S3 LCD 7] RGB panel up, %dx%d, pclk=%u MHz\n",
                kScreenWidth, kScreenHeight,
                static_cast<unsigned>(kPanelPclkHz / 1000000U));
  return true;
}

void ensureStorageLayout() {
  if (!g_littlefs_ready) return;
  LittleFS.mkdir("/_tile_grids");
  LittleFS.mkdir("/_tile_links");
}

}  // namespace

bool init() {
  Serial.println("[Device/Waveshare S3 LCD 7] Initialising board...");
  if (!initDisplay()) return false;
  backlightInit();
  if (!initTouch()) {
    Serial.println("[Device/Waveshare S3 LCD 7] Touch unavailable; continuing");
  }
  return true;
}

void update() {}

void displayPushPixels(int32_t x, int32_t y, int32_t w, int32_t h,
                       const uint16_t* data) {
  if (!g_display_ready || !g_framebuffer || !data || w <= 0 || h <= 0) return;
  if (x < 0) {
    data += -x;
    w += x;
    x = 0;
  }
  if (y < 0) {
    data += static_cast<size_t>(-y) * w;
    h += y;
    y = 0;
  }
  if (x + w > kScreenWidth) w = kScreenWidth - x;
  if (y + h > kScreenHeight) h = kScreenHeight - y;
  if (w <= 0 || h <= 0) return;
  if (!g_frameOpen) beginFrame();

  // Only the flip fits a physically landscape panel.
  const bool flipped = (g_rotation & 0x02) != 0;
  for (int32_t row = 0; row < h; ++row) {
    const uint16_t* src = data + static_cast<size_t>(row) * w;
    const int32_t target_row = flipped ? (y + h - 1 - row) : (y + row);
    uint16_t* dst = g_framebuffer + static_cast<size_t>(target_row) * kScreenWidth + x;
    if (!flipped) {
      memcpy(dst, src, static_cast<size_t>(w) * sizeof(uint16_t));
    } else {
      for (int32_t column = 0; column < w; ++column) dst[w - 1 - column] = src[column];
    }
  }
  syncRegion(g_framebuffer, x, y, w, h);

  // Remember what this frame changed, so the next frame can refresh it in
  // the buffer that is drawn into.
  if (g_damageX1 < g_damageX0) {
    g_damageX0 = x;
    g_damageY0 = y;
    g_damageX1 = x + w - 1;
    g_damageY1 = y + h - 1;
  } else {
    if (x < g_damageX0) g_damageX0 = x;
    if (y < g_damageY0) g_damageY0 = y;
    if (x + w - 1 > g_damageX1) g_damageX1 = x + w - 1;
    if (y + h - 1 > g_damageY1) g_damageY1 = y + h - 1;
  }
}

void displayPushPixelsDMA(int32_t x, int32_t y, int32_t w, int32_t h,
                          const uint16_t* data) {
  displayPushPixels(x, y, w, h, data);
}

bool displayTryFullFramePreview(int32_t x, int32_t y, int32_t w, int32_t h,
                                int32_t source_stride,
                                const uint16_t* data, size_t data_size,
                                bool byte_swap) {
  (void)x;
  (void)y;
  (void)w;
  (void)h;
  (void)source_stride;
  (void)data;
  (void)data_size;
  (void)byte_swap;
  return false;
}

void displayWaitDMA() {}

// The panel scans one of the two framebuffers. The UI is drawn into the other
// one and this call presents it: the driver takes the drawn buffer as the new
// source and the panel reads it from the next frame on. The area that the
// last frame changed is copied from the shown buffer into the drawn one at
// the start of a frame, so the drawn buffer is always a complete picture
// without copying the whole screen every frame.
void displayWaitDisplay() {
  if (!g_display_ready || !g_panel) return;
  const uint8_t drawn = g_displayedBuffer == 0 ? 1 : 0;
  if (!g_framebuffers[drawn]) return;
  // A frame that drew nothing must not switch the panel: at boot the first
  // switch happens before the UI exists, and the panel would then read an
  // empty buffer while the UI is drawn into the other one.
  if (g_damageX1 < g_damageX0) {
    g_frameOpen = false;
    return;
  }
  const uint32_t frame_start = g_frame_complete_count;
  const esp_err_t err = esp_lcd_panel_draw_bitmap(
      g_panel, 0, 0, kScreenWidth, kScreenHeight, g_framebuffers[drawn]);
  if (err != ESP_OK) {
    Serial.printf("[Device/Waveshare S3 LCD 7] Buffer switch failed: %s\n",
                  esp_err_to_name(err));
    return;
  }
  constexpr uint32_t kPanelFramePeriodMs =
      ((kPanelHorizontalTotal * kPanelVerticalTotal * 1000U) +
       kPanelPclkHz - 1U) /
      kPanelPclkHz;
  if (!waitForFrameCompletions(frame_start, 3,
                               kPanelFramePeriodMs * 5U + 20U)) {
    Serial.println(
        "[Device/Waveshare S3 LCD 7] Frame presentation wait timed out");
  }
  g_previousX0 = g_damageX0;
  g_previousY0 = g_damageY0;
  g_previousX1 = g_damageX1;
  g_previousY1 = g_damageY1;
  g_damageX0 = 0;
  g_damageY0 = 0;
  g_damageX1 = -1;
  g_damageY1 = -1;
  g_displayedBuffer = drawn;
  g_framebuffer = g_framebuffers[g_displayedBuffer == 0 ? 1 : 0];
  g_frameOpen = false;
}

// Every frame is already shown whole (displayWaitDisplay switches the
// buffers), so a full-screen change needs nothing armed: LVGL's normal path.
bool displayBeginAtomicFrame(const char* reason) {
  (void)reason;
  return false;
}

void displayFillScreen(uint16_t color) {
  if (!g_display_ready || !g_framebuffer) return;
  for (int32_t row = 0; row < kScreenHeight; ++row) {
    uint16_t* line = g_framebuffer + static_cast<size_t>(row) * kScreenWidth;
    for (int32_t column = 0; column < kScreenWidth; ++column) line[column] = color;
  }
  syncRegion(g_framebuffer, 0, 0, kScreenWidth, kScreenHeight);
}

void displaySetRotation(uint8_t rotation) {
  g_rotation = rotation & 0x03;
  if (g_rotation & 0x01) {
    // A quarter turn does not fit the landscape panel; keep the flip.
    g_rotation &= 0x02;
  }
}

void setBrightness(uint8_t value) {
  applyBrightness(value);
}

uint8_t getBrightness() {
  return g_brightness;
}

bool getTouch(int16_t& x, int16_t& y) {
  if (!g_touch_ready && !initTouch()) return false;

  const auto return_held_point = [&]() {
    if (!g_touch_active) return false;
    x = g_touch_x;
    y = g_touch_y;
    return true;
  };
  const auto return_held_or_fail_safe = [&]() {
    if (g_touch_error_streak < UINT8_MAX) ++g_touch_error_streak;
    if (!g_touch_active || g_touch_error_streak < kTouchErrorReleaseThreshold) {
      return return_held_point();
    }
    g_touch_active = false;
    g_touch_error_streak = 0;
    return false;
  };

  uint8_t status = 0;
  if (!readTouchRegisters(kTouchStatusRegister, &status, 1)) {
    return return_held_or_fail_safe();
  }
  g_touch_error_streak = 0;
  if ((status & 0x80) == 0) {
    // Bit 7 marks a new coordinate frame, not a finger on the glass.
    return return_held_point();
  }

  const uint8_t points = status & 0x0F;
  if (points == 0) {
    writeTouchRegister(kTouchStatusRegister, 0);
    g_touch_active = false;
    return false;
  }
  if (points > 5) {
    writeTouchRegister(kTouchStatusRegister, 0);
    return return_held_or_fail_safe();
  }

  uint8_t point[8] = {0};
  const bool read_ok =
      readTouchRegisters(kTouchPointRegister, point, sizeof(point));
  writeTouchRegister(kTouchStatusRegister, 0);
  if (!read_ok) {
    return return_held_or_fail_safe();
  }

  const uint16_t raw_x = static_cast<uint16_t>(point[0] | (point[1] << 8));
  const uint16_t raw_y = static_cast<uint16_t>(point[2] | (point[3] << 8));
  if (raw_x >= kScreenWidth || raw_y >= kScreenHeight) {
    return return_held_or_fail_safe();
  }

  int16_t mapped_x = static_cast<int16_t>(raw_x);
  int16_t mapped_y = static_cast<int16_t>(raw_y);
  if (g_rotation & 0x02) {
    mapped_x = static_cast<int16_t>(kScreenWidth - 1 - mapped_x);
    mapped_y = static_cast<int16_t>(kScreenHeight - 1 - mapped_y);
  }
  g_touch_x = mapped_x;
  g_touch_y = mapped_y;
  g_touch_active = true;
  x = mapped_x;
  y = mapped_y;
  return true;
}

void displaySleep() {
  applyBrightness(0);
}

void displayWake() {
  applyBrightness(g_brightness ? g_brightness : 160);
}

void displayWakeDark() {
  applyBrightness(0);
}

void displayPowerSaveOn() {
  displaySleep();
}

void displayPowerSaveOff() {
  displayWake();
}


void prepareForRestart() {
  applyBrightness(0);
  displayFillScreen(0x0000);
  delay(20);
}

bool initSDCard() {
  // This board has no microSD slot.
  return false;
}

bool storageReady() {
  return g_littlefs_ready;
}

fs::FS& storageFS() {
  return LittleFS;
}

void storageWriteBegin() {
  if (g_storage_write_depth < UINT16_MAX) ++g_storage_write_depth;
  if (g_storage_write_depth != 1) return;
  // The main-flash write stops the PSRAM cache for a moment. Hide the short
  // stall behind a blanked backlight and resynchronise the RGB stream
  // afterwards.
  if (!g_display_ready) return;
  const bool blackout = g_backlight_ready && g_applied_brightness != 0;
  if (blackout) {
    g_storage_blackout_active = true;
    g_storage_restore_brightness = g_applied_brightness;
    applyBrightness(0);
    delay(20);
  }
}

void storageWriteEnd() {
  if (g_storage_write_depth == 0) return;
  --g_storage_write_depth;
  if (g_storage_write_depth != 0) return;

  const bool restart_required = g_storage_blackout_active;
  const uint8_t restore_brightness = g_storage_restore_brightness;
  g_storage_blackout_active = false;
  g_storage_restore_brightness = 0;

  if (restart_required && g_panel) {
    esp_lcd_rgb_panel_restart(g_panel);
  }
  if (restart_required) applyBrightness(restore_brightness);
}

bool sdReady() {
  return false;
}

fs::FS& sdFS() {
  return LittleFS;
}

bool suspendSDCardForNetworkTransition() {
  return false;
}

bool resumeSDCardAfterNetworkTransition() {
  return false;
}

bool initLittleFS() {
  if (g_littlefs_ready) return true;
  if (!LittleFS.begin(true, "/littlefs", 10, "spiffs")) {
    Serial.println("[Device/Waveshare S3 LCD 7] LittleFS mount failed");
    return false;
  }
  g_littlefs_ready = true;
  ensureStorageLayout();
  Serial.printf("[Device/Waveshare S3 LCD 7] LittleFS ready, total=%u, used=%u\n",
                static_cast<unsigned>(LittleFS.totalBytes()),
                static_cast<unsigned>(LittleFS.usedBytes()));
  return true;
}

void migrateStorageFromSD() {
  if (!initLittleFS() || LittleFS.exists("/_migrated")) return;
  ensureStorageLayout();
  File flag = LittleFS.open("/_migrated", FILE_WRITE);
  if (flag) {
    flag.print("1");
    flag.close();
  }
}

}  // namespace DeviceWaveshareS3TouchLCD7

#endif  // defined(DEVICE_WAVESHARE_S3_TOUCH_LCD_7)
