// PC page: eight rings in two rows. Top: CPU load, CPU temperature, CPU fan, RAM.
// Bottom: GPU load, GPU temperature, GPU fan, VRAM. App launchers live on the Apps page.
#include <Arduino.h>
#include <lvgl.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "bus.h"
#include "format.h"
#include "page_registry.h"
#include "pages/pages.h"
#include "pages/pc_presence.h"
#include "protocol.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/widgets/ring_gauge.h"
#include "ui/widgets/state_view.h"

namespace {

constexpr float kCpuHot = 85.0f;  // °C: ring and text turn orange at or above
constexpr float kGpuHot = 83.0f;
constexpr float kCpuFanFloor = 2000.0f;  // RPM a fan ring is measured against until a faster speed is seen
constexpr float kGpuFanFloor = 3000.0f;
constexpr int kCellW = theme::kContentWidth / 4;  // 70
constexpr int kCellH = 120;
constexpr int kRing = 58;

struct Cell {
  lv_obj_t* ring;
  lv_obj_t* value;  // inside the ring
  lv_obj_t* sub;    // under the ring
};

PcStats g_stats{};
bool g_have_stats = false;
float g_cpu_fan_peak = 0, g_gpu_fan_peak = 0;

lv_obj_t* g_root = nullptr;
// Row-major: [0] CPU load, temp, fan, RAM; [1] GPU load, temp, fan, VRAM.
Cell g_cells[2][4];
lv_timer_t* g_tick = nullptr;
lv_obj_t* g_state = nullptr;
PcStatus g_shown = PcStatus::Connecting;
char g_state_text[80] = "";

lv_obj_t* label(lv_obj_t* parent, const lv_font_t* font, lv_color_t color) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, color, 0);
  lv_label_set_text(l, "");
  return l;
}

Cell make_cell(int row, int col, const char* icon, const char* title) {
  const int x = col * kCellW, y = row * kCellH;
  // Header: icon and name, centred together over the ring.
  lv_obj_t* head = lv_obj_create(g_root);
  lv_obj_remove_style_all(head);
  lv_obj_set_size(head, kCellW, 20);
  lv_obj_set_pos(head, x, y + 6);
  lv_obj_remove_flag(head, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(head, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(head, 3, 0);
  lv_obj_t* i = label(head, &db_icons_20, theme::secondary());
  lv_label_set_text(i, icon);
  lv_obj_t* t = label(head, &db_font_caption, theme::secondary());
  lv_label_set_text(t, title);

  Cell c;
  c.ring = ring_gauge_create(g_root, kRing);
  lv_obj_set_pos(c.ring, x + (kCellW - kRing) / 2, y + 30);
  c.value = label(c.ring, &db_font_headline, theme::label());
  lv_obj_center(c.value);
  c.sub = label(g_root, &db_font_caption, theme::secondary());
  lv_obj_set_width(c.sub, kCellW - 2);
  lv_label_set_long_mode(c.sub, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_align(c.sub, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_pos(c.sub, x + 1, y + 94);
  return c;
}

void set_cell(Cell& c, int pct, const char* value, const char* sub, bool hot) {
  const lv_color_t col = hot ? theme::warning() : theme::label();
  ring_gauge_set(c.ring, pct, col);
  lv_label_set_text(c.value, value);
  lv_obj_set_style_text_color(c.value, col, 0);
  lv_label_set_text(c.sub, sub);
  lv_obj_set_style_text_color(c.sub, hot ? theme::warning() : theme::secondary(), 0);
}

void set_load(Cell& c, float load) {
  int pct = static_cast<int>(lroundf(load));
  pct = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
  char v[8];
  snprintf(v, sizeof v, "%d%%", pct);
  set_cell(c, pct, v, "Load", false);
}

void set_temp(Cell& c, float temp, float hot_at, const char* part) {
  const bool hot = !std::isnan(temp) && temp >= hot_at;
  char v[16];
  format_temp(temp, v, sizeof v);
  set_cell(c, temp_ring_percent(temp), v, hot ? "Hot" : part, hot);
}

void set_fan(Cell& c, float rpm, float& peak, float floor_rpm, const char* sub) {
  char v[16];
  format_rpm(rpm, v, sizeof v);
  set_cell(c, fan_ring_percent(rpm, peak, floor_rpm), v, sub, false);
  // Four digits need the smaller font to fit inside the ring.
  lv_obj_set_style_text_font(c.value, strlen(v) > 3 ? &db_font_body : &db_font_headline, 0);
}

void set_memory(Cell& c, uint32_t used, uint32_t total) {
  if (total == 0) {
    set_cell(c, 0, "\xE2\x80\x94", "", false);
    return;
  }
  const int pct = static_cast<int>((used * 100ULL + total / 2) / total);
  char v[8], gb[12], sub[20];
  snprintf(v, sizeof v, "%d%%", pct > 100 ? 100 : pct);
  format_gb(used, gb, sizeof gb);
  snprintf(sub, sizeof sub, "%s GB", gb);
  set_cell(c, pct, v, sub, false);
}

void render_stats() {
  if (!g_root || !g_have_stats) return;
  set_load(g_cells[0][0], g_stats.cpu_load);
  set_temp(g_cells[0][1], g_stats.cpu_temp, kCpuHot, "CPU");
  set_fan(g_cells[0][2], g_stats.cpu_fan_rpm, g_cpu_fan_peak, kCpuFanFloor, "CPU rpm");
  set_memory(g_cells[0][3], g_stats.ram_used_mb, g_stats.ram_total_mb);
  set_load(g_cells[1][0], g_stats.gpu_load);
  set_temp(g_cells[1][1], g_stats.gpu_temp, kGpuHot, "GPU");
  set_fan(g_cells[1][2], g_stats.gpu_fan_rpm, g_gpu_fan_peak, kGpuFanFloor, "GPU rpm");
  set_memory(g_cells[1][3], g_stats.vram_used_mb, g_stats.vram_total_mb);
}

void render_state() {
  if (!g_root) return;
  const uint32_t now = millis();
  const PcStatus s = pc_presence_status(now);
  char text[80];
  if (s == PcStatus::Waiting) pc_presence_waiting_text(now, text, sizeof text);
  else if (s == PcStatus::Connecting) snprintf(text, sizeof text, "Connecting to your PC\xE2\x80\xA6");
  else text[0] = '\0';
  if (s == g_shown && strcmp(text, g_state_text) == 0) return;
  g_shown = s;
  snprintf(g_state_text, sizeof g_state_text, "%s", text);
  // Never seen: hide the empty layout entirely. Seen before: grey the last values behind it.
  const bool opaque = s == PcStatus::Connecting || (s == PcStatus::Waiting && !g_have_stats);
  state_view_set(g_state, s == PcStatus::Live ? ViewState::Live : (opaque ? ViewState::Connecting : ViewState::Unavailable),
                 text);
}

void on_stats(Topic, const void* p, void*) {
  g_stats = *static_cast<const PcStats*>(p);
  g_have_stats = true;
  render_stats();
  render_state();
}

void on_link(Topic, const void*, void*) { render_state(); }

void tick(lv_timer_t*) { render_state(); }

// The shell deletes the page when it is left; everything below is built again on return.
void on_deleted(lv_event_t*) {
  lv_timer_delete(g_tick);
  g_tick = nullptr;
  g_root = g_state = nullptr;
}

void create(void* parent) {
  g_root = static_cast<lv_obj_t*>(parent);
  lv_obj_add_event_cb(g_root, on_deleted, LV_EVENT_DELETE, nullptr);
  g_cells[0][0] = make_cell(0, 0, ICON_CPU, "CPU");
  g_cells[0][1] = make_cell(0, 1, ICON_THERMO, "Temp");
  g_cells[0][2] = make_cell(0, 2, ICON_FAN, "Fan");
  g_cells[0][3] = make_cell(0, 3, ICON_RAM, "RAM");
  g_cells[1][0] = make_cell(1, 0, ICON_GPU, "GPU");
  g_cells[1][1] = make_cell(1, 1, ICON_THERMO, "Temp");
  g_cells[1][2] = make_cell(1, 2, ICON_FAN, "Fan");
  g_cells[1][3] = make_cell(1, 3, ICON_RAM, "VRAM");
  lv_obj_t* rule = lv_obj_create(g_root);  // hairline between the CPU and GPU rows
  lv_obj_remove_style_all(rule);
  lv_obj_set_size(rule, theme::kContentWidth - 16, 1);
  lv_obj_set_pos(rule, 8, kCellH - 1);
  lv_obj_set_style_bg_color(rule, theme::control(), 0);
  lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
  g_state = state_view_create(g_root);
  g_shown = PcStatus::Connecting;
  g_state_text[0] = 1;  // force the first render
  render_stats();
  render_state();
  g_tick = lv_timer_create(tick, 500, nullptr);
}

}  // namespace

void page_pc_register() {
  pc_presence_init();
  bus_subscribe(Topic::PcStats, on_stats, nullptr);
  bus_subscribe(Topic::Link, on_link, nullptr);
  registry_add(PageInfo{"pc", "PC", 0xE11D /* monitor */, 10, create, nullptr, nullptr});
}
