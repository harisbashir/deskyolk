#include "hal/display.h"

#include <Arduino.h>
#include <Preferences.h>

#include "hal/lgfx_device.h"
#include "hal/backlight.h"
#include "hal/touch_cal.h"

namespace {
CydDisplay g_tft;
PanelOptions g_opts{false, false};

constexpr int kBufLines = 16;
lv_color_t* g_buf1 = nullptr;
#ifdef DB_DEBUG_TOOLS
bool g_snapping = false;
#endif

void flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px) {
  const int32_t w = lv_area_get_width(area);
  const int32_t h = lv_area_get_height(area);
  g_tft.startWrite();
  g_tft.setAddrWindow(area->x1, area->y1, w, h);
  g_tft.writePixels(reinterpret_cast<lgfx::rgb565_t*>(px), w * h);
  g_tft.endWrite();
#ifdef DB_DEBUG_TOOLS
  if (g_snapping) {
    Serial.printf("SNAP %d %d %d %d\n", static_cast<int>(area->x1), static_cast<int>(area->y1),
                  static_cast<int>(w), static_cast<int>(h));
    Serial.write(px, static_cast<size_t>(w * h * 2));
    Serial.flush();
  }
#endif
  lv_display_flush_ready(disp);
}

void touch_cb(lv_indev_t*, lv_indev_data_t* data) {
  uint16_t x, y;
  const bool pressed = g_tft.getTouch(&x, &y);
  if (backlight_touch(pressed)) {  // the tap that wakes a dimmed screen
    data->state = LV_INDEV_STATE_RELEASED;
    return;
  }
  if (pressed) {
    data->point.x = x;
    data->point.y = y;
    data->state = LV_INDEV_STATE_PRESSED;
  } else {
    data->state = LV_INDEV_STATE_RELEASED;
  }
}

uint32_t tick_cb() { return millis(); }

void load_panel_options() {
  Preferences p;
  p.begin("display", true);
  g_opts.invert = p.getBool("invert", false);
  g_opts.bgr = p.getBool("bgr", false);
  p.end();
}
}  // namespace

CydDisplay& display_device() { return g_tft; }

void display_begin() {
  load_panel_options();
  g_tft.setPanelOptions(g_opts.invert, g_opts.bgr);
  g_tft.init();
  g_tft.setRotation(1);  // landscape
  g_tft.setBrightness(200);
  g_tft.fillScreen(TFT_BLACK);

  if (!touch_cal_load()) touch_cal_run();

  lv_init();
  lv_tick_set_cb(tick_cb);

  const size_t buf_px = DB_SCREEN_W * kBufLines;
  g_buf1 = static_cast<lv_color_t*>(heap_caps_malloc(buf_px * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));

  lv_display_t* disp = lv_display_create(DB_SCREEN_W, DB_SCREEN_H);
  lv_display_set_flush_cb(disp, flush_cb);
  // One buffer: flush_cb is synchronous, so a second buffer would never be
  // filled while the first is sent. The saved RAM goes to the LVGL pool.
  lv_display_set_buffers(disp, g_buf1, nullptr, buf_px * 2, LV_DISPLAY_RENDER_MODE_PARTIAL);

  lv_indev_t* indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touch_cb);
}

void display_loop() { lv_timer_handler(); }

PanelOptions display_panel_options() { return g_opts; }

void display_set_panel_options(const PanelOptions& opts, bool save) {
  g_opts = opts;
  g_tft.setPanelOptions(opts.invert, opts.bgr);
  g_tft.init();
  g_tft.setRotation(1);
  touch_cal_load();
  lv_obj_invalidate(lv_screen_active());
  if (save) {
    Preferences p;
    p.begin("display", false);
    p.putBool("invert", opts.invert);
    p.putBool("bgr", opts.bgr);
    p.end();
  }
}

void display_set_backlight(uint8_t level) { g_tft.setBrightness(level); }

#ifdef DB_DEBUG_TOOLS
void display_snap(const char* name) {
  lv_refr_now(nullptr);  // flush anything pending so the snap holds one frame
  Serial.printf("SNAPBEGIN %s\n", name);
  g_snapping = true;
  lv_obj_invalidate(lv_screen_active());
  lv_obj_invalidate(lv_layer_top());
  lv_refr_now(nullptr);
  g_snapping = false;
  Serial.println("SNAPEND");
}
#endif
