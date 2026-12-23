// Renders DeskYolk's screens on the host, for README screenshots.
// Real UI, page and model code; Wi-Fi, the companion link, Moonraker and the
// panel are replaced by the stand-ins below. Each scene writes <out>/<name>.rgb
// (raw RGB565, 320x240, little-endian); make_shots.py turns them into PNGs.
#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <lvgl.h>
#include <sys/time.h>

#include <cstdio>
#include <cstring>
#include <ctime>

#include "bus.h"
#include "debug/debug_tools.h"
#include "hal/backlight.h"
#include "hal/display.h"
#include "hal/touch_cal.h"
#include "pages/pages.h"
#include "pages/klipper/klipper_view.h"
#include "protocol.h"
#include "services/bambu.h"
#include "services/companion_link.h"
#include "services/env.h"
#include "services/moonraker.h"
#include "services/printers.h"
#include "services/ota.h"
#include "services/settings.h"
#include "services/wifi_setup.h"
#include "ui/device_sheet.h"
#include "ui/icons.h"
#include "ui/pair_sheet.h"
#include "ui/shell.h"
#include "ui/theme.h"
#include "ui/timer_alert.h"

// ---- Arduino core ----
SimSerial Serial;
SimEsp ESP;
SimWiFi WiFi;
SimLittleFS LittleFS;
namespace {
uint32_t g_ms = 1000;
time_t g_epoch = 0;  // wall clock at g_ms == 0
}  // namespace
uint32_t millis() { return g_ms; }
void sim_advance(uint32_t ms) { g_ms += ms; }
extern "C" time_t __wrap_time(time_t* t) {
  const time_t now = g_epoch ? g_epoch + g_ms / 1000 : 0;
  if (t) *t = now;
  return now;
}
extern "C" int __wrap_settimeofday(const struct timeval* tv, const void*) {
  g_epoch = tv->tv_sec - g_ms / 1000;
  return 0;
}

// ---- hal ----
namespace {
constexpr int kW = 320, kH = 240;
uint16_t g_fb[kW * kH];
lv_display_t* g_disp = nullptr;
void flush_cb(lv_display_t* d, const lv_area_t*, uint8_t*) { lv_display_flush_ready(d); }
}  // namespace
void display_begin() {
  lv_init();
  lv_tick_set_cb(millis);
  g_disp = lv_display_create(kW, kH);
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(g_disp, g_fb, nullptr, sizeof g_fb, LV_DISPLAY_RENDER_MODE_DIRECT);
  lv_display_set_flush_cb(g_disp, flush_cb);
}
void display_loop() { lv_timer_handler(); }
PanelOptions display_panel_options() { return {false, false}; }
void display_set_panel_options(const PanelOptions&, bool) {}
void display_set_backlight(uint8_t) {}
void display_snap(const char* name) {
  lv_obj_invalidate(lv_screen_active());
  lv_obj_invalidate(lv_layer_top());
  lv_refr_now(nullptr);
  char path[256];
  snprintf(path, sizeof path, "%s/%s.rgb", getenv("SIM_OUT") ? getenv("SIM_OUT") : ".", name);
  FILE* f = fopen(path, "wb");
  if (!f) { perror(path); exit(1); }
  fwrite(g_fb, sizeof g_fb, 1, f);
  fclose(f);
  fprintf(stderr, "wrote %s\n", path);
}
bool touch_cal_load() { return true; }
void touch_cal_run() {}
void touch_cal_clear() {}

// ---- services that need a network ----
namespace {
LinkState g_link{};
KlipperState g_klipper[kMaxPrinters]{};
WifiState g_wifi{true, false, -52, 0};
}  // namespace
void companion_link_begin() {}
void companion_link_loop() {}
bool companion_send_cmd(const char*, int32_t) { return g_link.authed; }
const LinkState& companion_link_state() { return g_link; }
void companion_link_cancel_pairing() {}
void companion_link_drop_session() {}

void moonraker_begin() {}
void moonraker_loop() {}
void moonraker_reconfigure() {}
void moonraker_drop_callbacks() {}
const KlipperState& moonraker_state(int slot) { return g_klipper[slot >= 0 && slot < kMaxPrinters ? slot : 0]; }
uint32_t moonraker_generation(int) { return 1; }
void moonraker_debug_set(int slot, const PrinterState& p) {
  if (slot < 0 || slot >= kMaxPrinters) return;
  g_klipper[slot].configured = true;
  g_klipper[slot].printer = p;
  printers_publish(slot);
}
bool moonraker_call(int, const char*, const char*) { return true; }
bool moonraker_gcode(int, const char*) { return true; }
void moonraker_list_files(int, void (*cb)(const FileEntry*, size_t)) {
  if (getenv("SIM_STRESS")) {  // as many rows as the page can hold
    static FileEntry many[kMaxFiles];
    for (auto& f : many) snprintf(f.path, sizeof f.path, "Printer_0.4mm_PETG_long_slicer_name_%d.gcode", int(&f - many));
    cb(many, kMaxFiles);
    return;
  }
  static FileEntry files[] = {{"benchy.gcode", 0, 2460}, {"cable_clip_x4.gcode", 0, 1980},
                              {"desk_stand_v3.gcode", 0, 15120}, {"calibration_cube.gcode", 0, 1260}};
  cb(files, 4);
}
void moonraker_list_macros(int, void (*cb)(const char* const*, size_t)) {
  if (getenv("SIM_STRESS")) {
    static char names[kMaxMacros][32];
    static const char* many[kMaxMacros];
    for (size_t i = 0; i < kMaxMacros; ++i) {
      snprintf(names[i], sizeof names[i], "%sFILAMENT_%d", i < 6 ? "PREHEAT_" : "LOAD_", int(i));
      many[i] = names[i];
    }
    cb(many, kMaxMacros);
    return;
  }
  static const char* const m[] = {"LOAD_FILAMENT", "UNLOAD_FILAMENT", "PURGE_LINE", "BED_MESH_CALIBRATE"};
  cb(m, 4);
}

void wifi_setup_begin() {}
void wifi_setup_loop() {}
const WifiState& wifi_state() { return g_wifi; }
void wifi_forget() {}

bool ota_begin_session(uint32_t, const char*) { return false; }
bool ota_write(uint32_t, const uint8_t*, size_t) { return false; }
bool ota_finish() { return false; }
void ota_abort() {}
bool ota_active() { return false; }
int ota_percent() { return 0; }

// ---- scenes ----
namespace {
void run(uint32_t ms) {
  for (uint32_t t = 0; t < ms; t += 5) {
    sim_advance(5);
    lv_timer_handler();
  }
}

void snap(const char* page, const char* name) {
  if (page) shell_show_page(page);
  run(600);
  display_snap(name);
}

void link_state(Topic, const void* p, void*) { g_link = *static_cast<const LinkState*>(p); }
void publish_extras() {
  AppList apps{};
  const char* names[] = {"Browser", "Mail", "Terminal", "Editor", "Files", "Games"};
  apps.count = 6;
  for (int i = 0; i < 6; ++i) {
    apps.slots[i].slot = i;
    snprintf(apps.slots[i].name, sizeof apps.slots[i].name, "%s", names[i]);
    apps.slots[i].icon_id = 101 + i;
  }
  bus_publish(Topic::Apps, &apps);
  for (int i = 0; i < 6; ++i) {
    ImageReady r{static_cast<uint32_t>(101 + i)};
    bus_publish(Topic::AppIcon, &r);
  }

  Media m{};
  snprintf(m.title, sizeof m.title, "Slow Morning Light");
  snprintf(m.artist, sizeof m.artist, "The Placeholder Trio");
  snprintf(m.app, sizeof m.app, "Music");
  m.playing = true;
  m.position_s = 83;
  m.duration_s = 224;
  m.volume = 42;
  m.art_id = 7;
  bus_publish(Topic::Media, &m);
  ImageReady art{7};
  bus_publish(Topic::MediaArt, &art);

  PrinterState p = g_klipper[0].printer;
  p.phase = PrintPhase::Printing;
  p.progress = 0.42f;
  p.elapsed_s = 1820;
  p.eta_s = 41 * 60;
  p.layer = 63;
  p.layer_total = 150;
  p.nozzle = 214.6f;
  p.nozzle_target = 215;
  p.bed = 60.1f;
  p.bed_target = 60;
  p.fan = 1.0f;
  p.speed_pct = 100;
  p.flow_pct = 100;
  p.homed_x = p.homed_y = p.homed_z = true;
  p.filament_present = true;
  p.busy = true;
  p.klippy = 1;
  p.print_state = static_cast<uint8_t>(PrintPhase::Printing);
  snprintf(p.filename, sizeof p.filename, "benchy.gcode");
  moonraker_debug_set(0, p);

  BambuState b{};
  bambu_reset(b);
  b.phase = BambuPhase::Printing;
  b.percent = 87;
  b.remaining_min = 12;
  b.layer = 85;
  b.layer_total = 98;
  b.nozzle = 220;
  b.nozzle_target = 220;
  b.bed = 65;
  b.bed_target = 65;
  b.ams_color = 0xFFE8A33D;
  snprintf(b.filename, sizeof b.filename, "planter.3mf");
  bambu_set(1, b);
}

void wifi_setup_screen() {
  // Same layout as services/wifi_setup.cpp's portal view (that file needs the ESP32 network stack).
  lv_obj_t* s = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s);
  lv_obj_set_size(s, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_bg_color(s, theme::bg(), 0);
  lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(s, 24, 0);
  lv_obj_set_flex_flow(s, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(s, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_row(s, 10, 0);
  lv_obj_t* icon = lv_label_create(s);
  lv_obj_set_style_text_font(icon, &db_icons_28, 0);
  lv_obj_set_style_text_color(icon, theme::accent(), 0);
  lv_label_set_text(icon, ICON_WIFI);
  lv_obj_t* title = lv_label_create(s);
  lv_obj_set_style_text_font(title, &db_font_title, 0);
  lv_label_set_text(title, "Set Up Wi-Fi");
  lv_obj_t* body = lv_label_create(s);
  lv_obj_set_width(body, LV_PCT(100));
  lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_color(body, theme::secondary(), 0);
  lv_label_set_text(body,
                    "On your phone, join the Wi-Fi network \"DeskYolk-Setup\". A setup page opens; "
                    "pick your network there.");
  run(300);
  display_snap("wifi-setup");
  lv_obj_delete(s);
}

// SIM_STRESS=<taps>: random taps, swipes and holds across the whole UI, to catch
// widgets used after their page was deleted (build with ASAN) and a growing LVGL pool.
lv_point_t g_touch{};
bool g_pressed = false;
void touch_read(lv_indev_t*, lv_indev_data_t* d) {
  d->point = g_touch;
  d->state = g_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void stress(int taps) {
  PrinterList& list = settings().printers;
  list.count = kMaxPrinters;
  for (int i = 0; i < kMaxPrinters; ++i) {
    list.slots[i].kind = i == 1 ? PrinterKind::Bambu : PrinterKind::Klipper;
    snprintf(list.slots[i].name, sizeof list.slots[i].name, "Printer number %d", i);
    PrinterState p = g_klipper[0].printer;
    p.object_count = kMaxObjects;
    for (int o = 0; o < int(kMaxObjects); ++o) snprintf(p.objects[o], sizeof p.objects[o], "object_part_%d", o);
    if (i != 1) moonraker_debug_set(i, p);
  }
  lv_indev_t* indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touch_read);
  srand(1);
  static const char* const kPages[] = {"home", "pc", "apps", "music", "printers"};
  for (int i = 0; i < taps; ++i) {
    if (i % 25 == 0) shell_show_page(kPages[rand() % 5]);
    if (i % 25 == 12) shell_show_page("printers"), klipper_view_open(0);
    if (i % 200 == 13 && !lv_obj_get_child_count(lv_layer_top())) {  // every tab in turn
      for (int t = 0; t < 5; ++t) {
        g_touch = {theme::kRailWidth + theme::kContentWidth * (2 * t + 1) / 10, 60};
        g_pressed = true, run(60), g_pressed = false, run(300);
        lv_mem_monitor_t m;
        lv_mem_monitor(&m);
        fprintf(stderr, "tab %d: LVGL used %u\n", t, unsigned(m.total_size - m.free_size));
      }
    }
    if (i % 40 == 0) publish_extras();
    if (i % 90 == 0) printers_publish(kAllPrinters);
    g_touch = {rand() % kW, rand() % kH};
    g_pressed = true;
    const int kind = rand() % 10;
    if (kind == 0) {
      for (int s = 0; s < 8; ++s) g_touch.x += g_touch.x > kW / 2 ? -15 : 15, run(20);
    } else {
      run(kind == 1 ? 1800 : 60);
    }
    g_pressed = false;
    run(60 + rand() % 400);
    if (i % 500 == 0) {
      lv_mem_monitor_t m;
      lv_mem_monitor(&m);
      fprintf(stderr, "stress %d: LVGL used %u, peak %u\n", i, unsigned(m.total_size - m.free_size), unsigned(m.max_used));
    }
  }
}
}  // namespace

int main() {
  settings_load();
  settings().paired = true;
  display_begin();
  backlight_begin();
  timer_alert_init();
  env_begin();
  theme::apply(lv_display_get_default());
  pages_register_all();
  shell_create();
  shell_set_rail_hold(device_sheet_show);
  pair_sheet_init();
  bus_subscribe(Topic::Link, link_state, nullptr);

  wifi_setup_screen();

  debug_command("#demo 1");
  publish_extras();
  run(1500);
  if (const char* n = getenv("SIM_STRESS")) {
    stress(atoi(n));
    return 0;
  }
  snap("home", "home");
  snap("pc", "pc");
  snap("apps", "apps");
  snap("music", "music");
  snap("printers", "printers");
  klipper_view_open(0);
  snap(nullptr, "klipper");
  shell_pop();

  LinkState pairing{};
  pairing.connected = true;
  pairing.pair_code = 482913;
  pairing.pair_deadline_ms = millis() + 118000;
  bus_publish(Topic::Link, &pairing);
  snap(nullptr, "pair");
  return 0;
}
