// Status tab: progress, pause/resume, cancel, speed, flow, Z babystep, part
// fan and exclude object.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "format.h"
#include "pages/klipper/klipper_view.h"
#include "ui/theme.h"
#include "ui/widgets/confirm_sheet.h"
#include "ui/widgets/ring_gauge.h"
#include "ui/widgets/stepper.h"

namespace {
constexpr uint32_t kBusyMs = 15000;  // give up on "Pausing…" if the state never changes
constexpr int kMaxObjRows = kMaxObjects;

lv_obj_t* g_ring = nullptr;
lv_obj_t* g_pct = nullptr;
lv_obj_t* g_phase = nullptr;
lv_obj_t* g_file = nullptr;
lv_obj_t* g_time = nullptr;
lv_obj_t* g_temps = nullptr;
lv_obj_t* g_pause = nullptr;
lv_obj_t* g_cancel = nullptr;
lv_obj_t* g_speed = nullptr;
lv_obj_t* g_flow = nullptr;
lv_obj_t* g_zoff = nullptr;
lv_obj_t* g_fan_value = nullptr;
lv_obj_t* g_fan = nullptr;
lv_obj_t* g_obj_title = nullptr;
lv_obj_t* g_obj_list = nullptr;
lv_obj_t* g_obj_btn[kMaxObjRows] = {};
uint8_t g_obj_count = 0;
uint32_t g_obj_sig = 0;

PrintPhase g_busy_from = PrintPhase::Offline;
uint32_t g_busy_ms = 0;
bool g_busy = false;
int g_exclude_index = -1;

uint32_t objects_signature(const PrinterState& p) {
  uint32_t h = 2166136261u ^ p.object_count;
  for (int i = 0; i < p.object_count; ++i) {
    for (const char* c = p.objects[i]; *c; ++c) h = (h ^ static_cast<uint8_t>(*c)) * 16777619u;
  }
  return h;
}

const PrinterState& now() { return sv_state().printer; }

void on_pause(lv_event_t*) {
  const PrinterState& p = now();
  if (!sv_allowed(canPause(p))) return;
  const bool resume = p.phase == PrintPhase::Paused;
  if (!sv_call(resume ? "printer.print.resume" : "printer.print.pause", "{}")) return;
  g_busy = true;
  g_busy_from = p.phase;
  g_busy_ms = lv_tick_get();
  sv_button_text(g_pause, resume ? "Resuming…" : "Pausing…");
  sv_enable(g_pause, false);
}

void do_cancel(void*) {
  if (!sv_allowed(canCancel(now()))) return;
  sv_call("printer.print.cancel", "{}");
}

void on_cancel(lv_event_t*) {
  const PrinterState& p = now();
  if (!sv_allowed(canCancel(p))) return;
  confirm_sheet_show("Cancel print?", "The print stops and can't be resumed.", "Cancel Print", true, do_cancel,
                     nullptr, "Keep Printing");
}

void on_speed(float v, void*) {
  char g[24];
  snprintf(g, sizeof g, "M220 S%d", static_cast<int>(lroundf(v)));
  sv_gcode(g);
}

void on_flow(float v, void*) {
  char g[24];
  snprintf(g, sizeof g, "M221 S%d", static_cast<int>(lroundf(v)));
  sv_gcode(g);
}

void on_babystep(lv_event_t* e) {
  const int hundredths = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  char g[64];
  snprintf(g, sizeof g, "SET_GCODE_OFFSET Z_ADJUST=%s0.0%d MOVE=1", hundredths < 0 ? "-" : "", abs(hundredths));
  sv_gcode(g);
}

void on_fan(lv_event_t* e) {
  lv_obj_t* s = static_cast<lv_obj_t*>(lv_event_get_target(e));
  const int pct = lv_slider_get_value(s);
  char t[8];
  snprintf(t, sizeof t, "%d%%", pct);
  sv_text(g_fan_value, t);
  if (lv_event_get_code(e) != LV_EVENT_RELEASED) return;
  char g[24];
  snprintf(g, sizeof g, "M106 S%d", (pct * 255 + 50) / 100);
  sv_gcode(g);
}

void do_exclude(void*) {
  const PrinterState& p = now();
  if (g_exclude_index < 0 || g_exclude_index >= p.object_count) return;
  if (!sv_allowed(canCancel(p))) return;  // only while a print runs
  char g[96];
  snprintf(g, sizeof g, "EXCLUDE_OBJECT NAME=%s", p.objects[g_exclude_index]);
  sv_gcode(g);
}

void on_exclude(lv_event_t* e) {
  const int i = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  const PrinterState& p = now();
  if (i >= p.object_count || (p.excluded_mask & (1u << i))) return;
  if (!sv_allowed(canCancel(p))) return;
  g_exclude_index = i;
  static char title[96];
  snprintf(title, sizeof title, "Skip %s?", p.objects[i]);
  confirm_sheet_show(title, "The printer stops printing this object for the rest of the print.", "Skip Object", true,
                     do_exclude, nullptr);
}

lv_obj_t* labelled_row(lv_obj_t* body, const char* name) {
  lv_obj_t* r = sv_row(body);
  sv_label(r, &db_font_body, theme::label(), name);
  return r;
}

void build_objects(lv_obj_t* body_list, const PrinterState& p) {
  lv_obj_clean(body_list);
  memset(g_obj_btn, 0, sizeof g_obj_btn);
  g_obj_count = p.object_count;
  for (int i = 0; i < p.object_count; ++i) {
    lv_obj_t* r = sv_row(body_list);
    lv_obj_t* n = sv_label(r, &db_font_caption, theme::label(), p.objects[i]);
    lv_obj_set_flex_grow(n, 1);
    lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
    g_obj_btn[i] = sv_button(r, nullptr, "Skip", theme::control(), on_exclude, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
  }
}

void create(lv_obj_t* body) {
  // Progress block.
  lv_obj_t* top = lv_obj_create(body);
  lv_obj_remove_style_all(top);
  lv_obj_set_size(top, LV_PCT(100), 72);
  lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
  g_ring = ring_gauge_create(top, 68);
  lv_obj_align(g_ring, LV_ALIGN_LEFT_MID, 0, 0);
  g_pct = sv_label(g_ring, &db_font_headline, theme::label());
  lv_obj_center(g_pct);
  lv_obj_t* col = lv_obj_create(top);
  lv_obj_remove_style_all(col);
  lv_obj_set_size(col, 168, LV_PCT(100));
  lv_obj_align(col, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_row(col, 2, 0);
  g_phase = sv_label(col, &db_font_caption, theme::secondary());
  g_file = sv_label(col, &db_font_body, theme::label());
  lv_obj_set_width(g_file, LV_PCT(100));
  lv_label_set_long_mode(g_file, LV_LABEL_LONG_DOT);
  g_time = sv_label(col, &db_font_caption, theme::secondary());
  g_temps = sv_label(col, &db_font_caption, theme::secondary());

  // Pause / Cancel.
  lv_obj_t* actions = sv_row(body);
  g_pause = sv_button(actions, ICON_PAUSE, "Pause", theme::accent(), on_pause);
  lv_obj_set_flex_grow(g_pause, 1);
  g_cancel = sv_button(actions, ICON_STOP, "Cancel", theme::destructive(), on_cancel);
  lv_obj_set_flex_grow(g_cancel, 1);

  g_speed = stepper_create(labelled_row(body, "Speed"), "%", 10, 10, 300, on_speed, nullptr);
  g_flow = stepper_create(labelled_row(body, "Flow"), "%", 1, 50, 150, on_flow, nullptr);

  lv_obj_t* zr = labelled_row(body, "Z Offset");
  g_zoff = sv_label(zr, &db_font_headline, theme::label());
  lv_obj_t* steps = sv_row(body);
  static const int kSteps[] = {-5, -1, 1, 5};
  static const char* const kStepText[] = {"-0.05", "-0.01", "+0.01", "+0.05"};
  for (int i = 0; i < 4; ++i) {
    lv_obj_t* b = sv_button(steps, nullptr, kStepText[i], theme::control(), on_babystep,
                            reinterpret_cast<void*>(static_cast<intptr_t>(kSteps[i])));
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_style_pad_hor(b, 0, 0);
  }

  lv_obj_t* fr = labelled_row(body, "Part Fan");
  g_fan_value = sv_label(fr, &db_font_headline, theme::label());
  g_fan = lv_slider_create(body);
  lv_obj_set_width(g_fan, LV_PCT(92));
  lv_obj_set_style_margin_hor(g_fan, 10, 0);
  lv_obj_set_height(g_fan, 8);
  lv_obj_set_ext_click_area(g_fan, 16);  // 40 px touch height
  lv_slider_set_range(g_fan, 0, 100);
  lv_obj_set_style_bg_color(g_fan, theme::control(), LV_PART_MAIN);
  lv_obj_set_style_bg_color(g_fan, theme::label(), LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(g_fan, theme::label(), LV_PART_KNOB);
  lv_obj_set_style_pad_all(g_fan, 6, LV_PART_KNOB);
  lv_obj_add_event_cb(g_fan, on_fan, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(g_fan, on_fan, LV_EVENT_RELEASED, nullptr);

  g_obj_title = sv_label(body, &db_font_caption, theme::secondary(), "Objects");
  g_obj_list = lv_obj_create(body);
  lv_obj_remove_style_all(g_obj_list);
  lv_obj_set_size(g_obj_list, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(g_obj_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(g_obj_list, 6, 0);
  lv_obj_remove_flag(g_obj_list, LV_OBJ_FLAG_SCROLLABLE);
  g_obj_count = 0;
  g_obj_sig = 0;
  g_busy = false;
}

lv_color_t phase_color(PrintPhase p) {
  switch (p) {
    case PrintPhase::Printing: return theme::ok();
    case PrintPhase::Paused: return theme::warning();
    case PrintPhase::Error: return theme::destructive();
    default: return theme::secondary();
  }
}

void update(const KlipperState& s) {
  if (!g_ring) return;
  const PrinterState& p = s.printer;
  const bool running = p.phase == PrintPhase::Printing || p.phase == PrintPhase::Paused;
  const bool has_job = running || p.phase == PrintPhase::Complete || p.phase == PrintPhase::Cancelled;
  char buf[96], a[16], b[16];

  const int pct = static_cast<int>(p.progress * 100.0f);
  ring_gauge_set(g_ring, has_job ? pct : 0, phase_color(p.phase));
  snprintf(buf, sizeof buf, "%d%%", has_job ? pct : 0);
  sv_text(g_pct, buf);

  switch (p.phase) {
    case PrintPhase::Printing: sv_text(g_phase, "Printing"); break;
    case PrintPhase::Paused: sv_text(g_phase, "Paused"); break;
    case PrintPhase::Complete: sv_text(g_phase, "Finished"); break;
    case PrintPhase::Cancelled: sv_text(g_phase, "Cancelled"); break;
    default: sv_text(g_phase, "Ready"); break;
  }
  lv_obj_set_style_text_color(g_phase, phase_color(p.phase), 0);
  sv_text(g_file, p.filename[0] ? p.filename : "No print");

  if (running) {
    format_duration(p.eta_s, a, sizeof a, false);
    if (p.layer_total > 0) snprintf(buf, sizeof buf, "%s left · Layer %d/%d", a, p.layer, p.layer_total);
    else snprintf(buf, sizeof buf, "%s left", a);
  } else if (has_job && p.elapsed_s > 0) {
    format_duration(p.elapsed_s, a, sizeof a, false);
    snprintf(buf, sizeof buf, "Took %s", a);
  } else {
    buf[0] = 0;
  }
  sv_text(g_time, buf);
  format_temp(p.nozzle, a, sizeof a);
  format_temp(p.bed, b, sizeof b);
  snprintf(buf, sizeof buf, "Nozzle %s · Bed %s", a, b);
  sv_text(g_temps, buf);

  // Pause / Resume.
  if (g_busy && (p.phase != g_busy_from || lv_tick_elaps(g_busy_ms) > kBusyMs)) g_busy = false;
  if (!g_busy) {
    const bool paused = p.phase == PrintPhase::Paused;
    lv_label_set_text(lv_obj_get_child(g_pause, 0), paused ? ICON_PLAY : ICON_PAUSE);
    sv_button_text(g_pause, paused ? "Resume" : "Pause");
    sv_enable(g_pause, canPause(p).ok);
  }
  sv_enable(g_cancel, canCancel(p).ok);

  stepper_set(g_speed, static_cast<float>(p.speed_pct));
  stepper_set(g_flow, static_cast<float>(p.flow_pct));
  snprintf(buf, sizeof buf, "%+.3f mm", static_cast<double>(p.z_offset));
  sv_text(g_zoff, buf);

  if (!lv_obj_has_state(g_fan, LV_STATE_PRESSED)) {
    const int fan = static_cast<int>(lroundf(p.fan * 100.0f));
    if (lv_slider_get_value(g_fan) != fan) lv_slider_set_value(g_fan, fan, LV_ANIM_OFF);
    snprintf(buf, sizeof buf, "%d%%", fan);
    sv_text(g_fan_value, buf);
  }

  // Objects: rebuilt only when the names change, Skip state every update.
  const uint32_t sig = objects_signature(p);
  if (sig != g_obj_sig || p.object_count != g_obj_count) {
    g_obj_sig = sig;
    build_objects(g_obj_list, p);
  }
  const bool show = p.object_count > 0;
  if (show) lv_obj_remove_flag(g_obj_title, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(g_obj_title, LV_OBJ_FLAG_HIDDEN);
  for (int i = 0; i < g_obj_count; ++i) {
    const bool excluded = p.excluded_mask & (1u << i);
    sv_button_text(g_obj_btn[i], excluded ? "Skipped" : "Skip");
    sv_enable(g_obj_btn[i], !excluded && running);
  }
}

void destroy() {
  g_ring = g_pct = g_phase = g_file = g_time = g_temps = nullptr;
  g_pause = g_cancel = g_speed = g_flow = g_zoff = g_fan_value = g_fan = nullptr;
  g_obj_title = g_obj_list = nullptr;
  memset(g_obj_btn, 0, sizeof g_obj_btn);
  g_obj_count = 0;
}
}  // namespace

const KlipperTab kTabStatus{"Status", create, update, destroy};
