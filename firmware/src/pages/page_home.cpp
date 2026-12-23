// Home: clock and weather, compact PC stats, the two most relevant printers, three quick PC
// actions and the 10/30 min goal timers. The first page after boot.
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
#include "pages/printer_status.h"
#include "protocol.h"
#include "services/bambu.h"
#include "services/companion_link.h"
#include "services/env.h"
#include "services/goal_timers.h"
#include "services/moonraker.h"
#include "services/pc_ctl.h"
#include "services/printers.h"
#include "ui/shell.h"
#include "ui/theme.h"
#include "ui/widgets/banner.h"
#include "ui/widgets/confirm_sheet.h"

namespace {

constexpr int kW = theme::kContentWidth;  // 280
constexpr int kM = 8;
constexpr int kInner = kW - 2 * kM;  // 264
constexpr int kStatsY = 76, kStatsH = 32;
constexpr int kPrintY = 114, kPrintH = 60, kLineH = 30;
constexpr int kRowY = 182, kRowH = 52;
constexpr int kActW = 44, kTmrW = 51, kBtnGap = 6, kGroupGap = 12;
constexpr int kTmrX = kM + 3 * kActW + 2 * kBtnGap + kGroupGap;  // 164

struct Stat {
  lv_obj_t* value;
  lv_obj_t* bar;
};
struct PrintLine {
  lv_obj_t* name;
  lv_obj_t* bar;
  lv_obj_t* status;
};
struct Action {
  lv_obj_t* btn;
  lv_obj_t* icon;
  lv_obj_t* text;
  PcAction action;
};
struct Timer {
  lv_obj_t* btn;
  lv_obj_t* icon;
  lv_obj_t* text;
  lv_obj_t* bar;
  int shown_s;  // -1 idle
};

lv_obj_t* g_root = nullptr;
lv_obj_t* g_time = nullptr;
lv_obj_t* g_ampm = nullptr;
lv_obj_t* g_date = nullptr;
lv_obj_t* g_wx_icon = nullptr;
lv_obj_t* g_wx_temp = nullptr;
lv_obj_t* g_wx_desc = nullptr;
Stat g_stats[3];
PrintLine g_lines[2];
lv_obj_t* g_more = nullptr;  // "+N" when more printers than lines
Action g_acts[kHomeActions];
Timer g_tmrs[kGoalTimers];
lv_timer_t* g_tick = nullptr;
PcStats g_pc{};
bool g_have_pc = false;
bool g_pc_live = false;  // stats are streaming (gauges)
bool g_pc_ctl = false;   // PC controls usable: connected and the PC app sends its control state
int g_shown_minute = -1;
bool g_shown_h24 = true;

lv_obj_t* label(lv_obj_t* parent, const lv_font_t* font, lv_color_t color, const char* text = "") {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, color, 0);
  lv_label_set_text(l, text);
  return l;
}

lv_obj_t* plain(lv_obj_t* parent) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}

lv_obj_t* card(int y, int h) {
  lv_obj_t* c = plain(g_root);
  lv_obj_set_size(c, kInner, h);
  lv_obj_set_pos(c, kM, y);
  lv_obj_set_style_bg_color(c, theme::card(), 0);
  lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(c, 10, 0);
  return c;
}

lv_obj_t* bar(lv_obj_t* parent, int w, int h, lv_color_t color) {
  lv_obj_t* b = lv_bar_create(parent);
  lv_obj_set_size(b, w, h);
  lv_bar_set_range(b, 0, 1000);
  lv_obj_set_style_bg_color(b, theme::control(), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(b, color, LV_PART_INDICATOR);
  lv_obj_set_style_radius(b, h / 2, LV_PART_MAIN);
  lv_obj_set_style_radius(b, h / 2, LV_PART_INDICATOR);
  lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
  return b;
}

lv_obj_t* button(int x, int w) {
  lv_obj_t* b = lv_obj_create(g_root);
  lv_obj_remove_style_all(b);
  lv_obj_add_style(b, theme::button_style(), 0);
  lv_obj_add_style(b, theme::button_pressed_style(), LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(b, theme::card(), 0);
  lv_obj_set_style_min_width(b, 0, 0);  // 44 px wide: the 52 px height keeps the target large
  lv_obj_set_size(b, w, kRowH);
  lv_obj_set_pos(b, x, kRowY);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
  return b;
}

// ---- clock and weather -------------------------------------------------------

void render_clock(bool force) {
  CivilTime t;
  const EnvState& env = env_state();
  if (!env_local_time(t)) {
    if (!force && g_shown_minute == -2) return;
    g_shown_minute = -2;
    lv_label_set_text(g_time, "--:--");
    lv_label_set_text(g_ampm, "");
    lv_label_set_text(g_date, "Waiting for time");
    return;
  }
  const int minute = t.hour * 60 + t.minute;
  if (!force && minute == g_shown_minute && env.h24 == g_shown_h24) return;
  g_shown_minute = minute;
  g_shown_h24 = env.h24;
  char buf[16];
  const char* ampm = "";
  format_clock(t, env.h24, buf, sizeof buf, &ampm);
  lv_label_set_text(g_time, buf);
  lv_label_set_text(g_ampm, ampm);
  format_date(t, buf, sizeof buf);
  lv_label_set_text(g_date, buf);
}

const char* wx_icon(WeatherKind k, bool day) {
  switch (k) {
    case WeatherKind::Clear: return day ? ICON_SUN : ICON_MOON;
    case WeatherKind::Partly: return day ? ICON_CLOUD_SUN : ICON_CLOUD_MOON;
    case WeatherKind::Cloudy: return ICON_CLOUD;
    case WeatherKind::Fog: return ICON_FOG;
    case WeatherKind::Drizzle: return ICON_DRIZZLE;
    case WeatherKind::Rain: return ICON_RAIN;
    case WeatherKind::Snow: return ICON_SNOW;
    case WeatherKind::Storm: return ICON_STORM;
  }
  return ICON_CLOUD;
}

const char* wx_name(WeatherKind k) {
  switch (k) {
    case WeatherKind::Clear: return "Clear";
    case WeatherKind::Partly: return "Partly cloudy";
    case WeatherKind::Cloudy: return "Cloudy";
    case WeatherKind::Fog: return "Fog";
    case WeatherKind::Drizzle: return "Drizzle";
    case WeatherKind::Rain: return "Rain";
    case WeatherKind::Snow: return "Snow";
    case WeatherKind::Storm: return "Storm";
  }
  return "";
}

void render_weather() {
  const EnvState& env = env_state();
  const bool fresh = env.has_wx && millis() - env.wx_ms < kWeatherStaleMs;
  if (env.wx_known && !env.has_wx) {
    lv_obj_add_flag(g_wx_icon, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(g_wx_temp, "");
    lv_label_set_text(g_wx_desc, "Set a city in the PC app");
    return;
  }
  lv_obj_remove_flag(g_wx_icon, LV_OBJ_FLAG_HIDDEN);
  if (!fresh) {
    lv_label_set_text(g_wx_icon, ICON_CLOUD);
    lv_obj_set_style_text_color(g_wx_icon, theme::secondary(), 0);
    lv_label_set_text(g_wx_temp, "\xE2\x80\x94");
    lv_label_set_text(g_wx_desc, env.has_wx ? "Weather out of date" : "");
    return;
  }
  lv_label_set_text(g_wx_icon, wx_icon(env.kind, env.day));
  lv_obj_set_style_text_color(g_wx_icon, theme::label(), 0);
  char t[12], hi[12], lo[12], buf[48];
  format_temp(env.temp, t, sizeof t);
  format_temp(env.hi, hi, sizeof hi);
  format_temp(env.lo, lo, sizeof lo);
  lv_label_set_text(g_wx_temp, t);
  snprintf(buf, sizeof buf, "%s \xC2\xB7 %s/%s", wx_name(env.kind), hi, lo);
  lv_label_set_text(g_wx_desc, buf);
}

// ---- PC stats ----------------------------------------------------------------

void render_stats() {
  const float load[3] = {g_pc.cpu_load, g_pc.gpu_load,
                         g_pc.ram_total_mb ? 100.0f * g_pc.ram_used_mb / g_pc.ram_total_mb : NAN};
  for (int i = 0; i < 3; ++i) {
    Stat& s = g_stats[i];
    if (!g_pc_live || !g_have_pc || std::isnan(load[i])) {
      lv_label_set_text(s.value, "\xE2\x80\x94");
      lv_bar_set_value(s.bar, 0, LV_ANIM_OFF);
      continue;
    }
    int pct = static_cast<int>(lroundf(load[i]));
    pct = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    lv_label_set_text_fmt(s.value, "%d%%", pct);
    lv_bar_set_value(s.bar, pct * 10, LV_ANIM_OFF);
  }
}

// ---- printers ----------------------------------------------------------------

// Each line: name | bar | status (the bar only while a job runs).
constexpr int kBarX = 86;
constexpr int kBarW = 64;

void set_line(PrintLine& l, bool active, int pct, const char* text, lv_color_t color, int inset = 0) {
  if (active) {
    lv_obj_remove_flag(l.bar, LV_OBJ_FLAG_HIDDEN);
    lv_bar_set_value(l.bar, (pct < 0 ? 0 : (pct > 100 ? 100 : pct)) * 10, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(l.bar, color, LV_PART_INDICATOR);
    lv_obj_set_x(l.status, kBarX + kBarW + 6);
    lv_obj_set_width(l.status, kInner - (kBarX + kBarW + 6) - 10 - inset);
    lv_obj_set_style_text_align(l.status, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_color(l.status, theme::label(), 0);
  } else {
    lv_obj_add_flag(l.bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_x(l.status, kBarX);
    lv_obj_set_width(l.status, kInner - kBarX - 10 - inset);
    lv_obj_set_style_text_align(l.status, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_color(l.status, color, 0);
  }
  lv_label_set_text(l.status, text);
}

void progress_text(int pct, int32_t left_s, char* out, size_t len) {
  char d[16];
  format_duration(left_s, d, sizeof d, false);
  if (left_s >= 0) snprintf(out, len, "%d%% \xC2\xB7 %s", pct, d);
  else snprintf(out, len, "%d%%", pct);
}

void render_klipper(PrintLine& line, const KlipperState& s, int inset) {
  const PrinterState& p = s.printer;
  if (!s.configured) {
    set_line(line, false, 0, "Not set up", theme::secondary(), inset);
    return;
  }
  const bool running = p.phase == PrintPhase::Printing || p.phase == PrintPhase::Paused;
  if (!running) {
    const lv_color_t c = p.phase == PrintPhase::Error ? theme::destructive() : theme::secondary();
    set_line(line, false, 0, phase_name(p.phase), c, inset);
    return;
  }
  const int pct = static_cast<int>(p.progress * 100.0f);
  char buf[32];
  if (p.phase == PrintPhase::Paused) snprintf(buf, sizeof buf, "Paused %d%%", pct);
  else progress_text(pct, p.eta_s, buf, sizeof buf);
  set_line(line, true, pct, buf, phase_color(p.phase), inset);
}

void render_bambu(PrintLine& line, const BambuState& b, int inset) {
  if (b.token_expired) {
    set_line(line, false, 0, "Signed out", theme::warning(), inset);
    return;
  }
  const bool running = b.phase == BambuPhase::Printing || b.phase == BambuPhase::Paused ||
                       b.phase == BambuPhase::Preparing;
  if (!running) {
    const lv_color_t c = b.phase == BambuPhase::Failed ? theme::destructive() : theme::secondary();
    set_line(line, false, 0, bambu_name(b.phase), c, inset);
    return;
  }
  char buf[32];
  if (b.phase == BambuPhase::Preparing) snprintf(buf, sizeof buf, "Preparing");
  else if (b.phase == BambuPhase::Paused) snprintf(buf, sizeof buf, "Paused %d%%", b.percent);
  else progress_text(b.percent, b.remaining_min >= 0 ? b.remaining_min * 60 : -1, buf, sizeof buf);
  set_line(line, true, b.percent, buf, bambu_color(b.phase), inset);
}

void show_line(PrintLine& l, bool on) {
  for (lv_obj_t* o : {l.name, l.status}) {
    if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  }
  if (!on) lv_obj_add_flag(l.bar, LV_OBJ_FLAG_HIDDEN);
}

// Printing, paused and failed printers first, then the rest in the user's order.
void render_printers() {
  if (!g_root) return;
  const PrinterList& l = printers();
  PrinterActivity act[kMaxPrinters];
  uint8_t order[kMaxPrinters];
  for (int i = 0; i < l.count; ++i) act[i] = printer_activity(i);
  printers_by_relevance(act, l.count, order);

  const int extra = l.count > 2 ? l.count - 2 : 0;
  if (extra) {
    lv_label_set_text_fmt(g_more, "+%d", extra);
    lv_obj_remove_flag(g_more, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(g_more, LV_OBJ_FLAG_HIDDEN);
  }
  if (l.count == 0) {
    show_line(g_lines[0], true);
    show_line(g_lines[1], false);
    lv_label_set_text(g_lines[0].name, "Printers");
    set_line(g_lines[0], false, 0, "Add them in DeskYolk on your PC", theme::secondary());
    return;
  }
  for (int n = 0; n < 2; ++n) {
    PrintLine& line = g_lines[n];
    if (n >= l.count) {
      show_line(line, false);
      continue;
    }
    show_line(line, true);
    const int slot = order[n];
    const int inset = n == 1 && extra ? 28 : 0;  // room for "+N"
    if (strcmp(lv_label_get_text(line.name), l.slots[slot].name) != 0) lv_label_set_text(line.name, l.slots[slot].name);
    switch (l.slots[slot].kind) {
      case PrinterKind::Klipper: render_klipper(line, moonraker_state(slot), inset); break;
      case PrinterKind::Bambu: render_bambu(line, bambu_state(slot), inset); break;
      default: set_line(line, false, 0, "Not supported yet", theme::secondary(), inset); break;
    }
  }
}

void on_printers_card(lv_event_t*) { shell_show_page("printers"); }

PrintLine make_line(lv_obj_t* parent, int y, const char* name) {
  PrintLine l;
  lv_obj_t* n = label(parent, &db_font_caption, theme::label(), name);
  lv_obj_set_width(n, kBarX - 16);
  lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
  lv_obj_set_height(n, lv_font_get_line_height(&db_font_caption));
  lv_obj_align(n, LV_ALIGN_TOP_LEFT, 10, y + (kLineH - 15) / 2);
  l.name = n;
  l.bar = bar(parent, kBarW, 6, theme::ok());
  lv_obj_set_pos(l.bar, kBarX, y + (kLineH - 6) / 2);
  l.status = label(parent, &db_font_caption, theme::label());
  lv_label_set_long_mode(l.status, LV_LABEL_LONG_DOT);
  lv_obj_set_height(l.status, lv_font_get_line_height(&db_font_caption));  // one line
  lv_obj_set_pos(l.status, kBarX, y + (kLineH - 15) / 2);
  return l;
}

// ---- quick actions -------------------------------------------------------------

struct ActionLook {
  const char* icon;
  const char* text;
  lv_color_t color;
};

ActionLook action_look(PcAction a, const PcCtlMsg& st) {
  switch (a) {
    case PcAction::Mic:
      if (st.has_mic && st.mic_muted) return {ICON_MIC_OFF, "Mic", theme::destructive()};
      return {ICON_MIC, "Mic", theme::label()};
    case PcAction::Mute:
      if (st.muted) return {ICON_MUTE, "Sound", theme::destructive()};
      return {ICON_VOLUME, "Sound", theme::label()};
    case PcAction::Output: return {ICON_SPEAKER, "Output", theme::label()};
    case PcAction::Lock: return {ICON_LOCK, "Lock", theme::label()};
    case PcAction::Sleep: return {ICON_MOON, "Sleep", theme::label()};
    case PcAction::Screenshot: return {ICON_SCISSORS, "Snip", theme::label()};
    case PcAction::None: break;
  }
  return {"", "", theme::label()};
}

void render_actions() {
  const PcCtlMsg& st = pc_ctl_state();
  for (int i = 0; i < kHomeActions; ++i) {
    Action& a = g_acts[i];
    a.action = st.home[i];
    if (a.action == PcAction::None) {
      lv_obj_add_flag(a.btn, LV_OBJ_FLAG_HIDDEN);
      continue;
    }
    lv_obj_remove_flag(a.btn, LV_OBJ_FLAG_HIDDEN);
    const ActionLook look = action_look(a.action, st);
    lv_label_set_text(a.icon, look.icon);
    // Faded colours, not style opacity: an opacity layer per button costs draw memory.
    const auto fade = [](lv_color_t c) { return g_pc_ctl ? c : lv_color_mix(c, theme::card(), LV_OPA_40); };
    lv_obj_set_style_text_color(a.icon, fade(look.color), 0);
    lv_label_set_text(a.text, look.text);
    lv_obj_set_style_text_color(a.text, fade(theme::secondary()), 0);
  }
}

void send_action(PcAction a) {
  if (!companion_send_cmd(pc_action_cmd(a), -1)) banner_show("PC not connected", theme::control(), 2000);
}

void on_sleep_confirm(void*) { send_action(PcAction::Sleep); }

void on_action(lv_event_t* e) {
  const int i = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  const PcAction a = g_acts[i].action;
  if (!g_pc_ctl) {
    banner_show(pc_presence_connected() ? "Update DeskYolk on your PC" : "PC not connected", theme::control(), 2500);
    return;
  }
  if (a == PcAction::Sleep) {
    confirm_sheet_show("Put PC to sleep?", "Wake it from the Actions page.", "Sleep", false, on_sleep_confirm, nullptr);
    return;
  }
  send_action(a);
}

// ---- goal timers ---------------------------------------------------------------

void render_timers() {
  if (!g_root) return;  // the stop sheet can outlive the page
  const uint32_t now = millis();
  for (int i = 0; i < kGoalTimers; ++i) {
    Timer& t = g_tmrs[i];
    GoalTimer& gt = goal_timer(i);
    const int s = gt.running() ? static_cast<int>(gt.remaining_s(now)) : -1;
    if (s == t.shown_s) continue;
    t.shown_s = s;
    if (s < 0) {
      lv_obj_set_style_bg_color(t.btn, theme::card(), 0);
      lv_obj_remove_flag(t.icon, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(t.bar, LV_OBJ_FLAG_HIDDEN);
      lv_obj_set_style_text_font(t.text, &db_font_caption, 0);
      lv_label_set_text_fmt(t.text, "%lu min", static_cast<unsigned long>(goal_timer_minutes(i)));
      lv_obj_align(t.text, LV_ALIGN_TOP_MID, 0, 31);
      continue;
    }
    lv_obj_set_style_bg_color(t.btn, lv_color_mix(theme::accent(), theme::card(), LV_OPA_50), 0);
    lv_obj_add_flag(t.icon, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(t.bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_font(t.text, &db_font_body, 0);
    lv_label_set_text_fmt(t.text, "%d:%02d", s / 60, s % 60);
    lv_obj_align(t.text, LV_ALIGN_TOP_MID, 0, 12);
    lv_bar_set_value(t.bar, 1000 - gt.progress_permille(now), LV_ANIM_OFF);
  }
}

void on_stop_confirm(void* ctx) {
  goal_timer(static_cast<int>(reinterpret_cast<intptr_t>(ctx))).cancel();
  render_timers();
}

void on_timer(lv_event_t* e) {
  const int i = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  GoalTimer& gt = goal_timer(i);
  if (!gt.running()) {
    goal_timer_start(i, goal_timer_minutes(i) * 60UL * 1000UL);
    render_timers();
    return;
  }
  static char body[48];
  const uint32_t s = gt.remaining_s(millis());
  snprintf(body, sizeof body, "%lu:%02lu left on the %lu min timer.", static_cast<unsigned long>(s / 60),
           static_cast<unsigned long>(s % 60), static_cast<unsigned long>(goal_timer_minutes(i)));
  confirm_sheet_show("Stop timer?", body, "Stop", true, on_stop_confirm, reinterpret_cast<void*>(static_cast<intptr_t>(i)),
                     "Keep");
}

// ---- wiring --------------------------------------------------------------------

bool pc_controls_live() { return pc_presence_connected() && pc_ctl_known(); }

void refresh_presence() {
  const bool live = pc_presence_status(millis()) == PcStatus::Live;
  const bool ctl = pc_controls_live();
  if (live != g_pc_live) {
    g_pc_live = live;
    render_stats();
  }
  if (ctl != g_pc_ctl) {
    g_pc_ctl = ctl;
    render_actions();
  }
}

void tick(lv_timer_t*) {
  if (!g_root) return;
  render_clock(false);
  render_timers();
  refresh_presence();
  static uint32_t last_wx = 0;
  if (millis() - last_wx > 60000) {  // the stale cut-off is in hours; once a minute is plenty
    last_wx = millis();
    render_weather();
  }
}

void on_stats(Topic, const void* p, void*) {
  g_pc = *static_cast<const PcStats*>(p);
  g_have_pc = true;
  if (!g_root) return;
  g_pc_live = pc_presence_status(millis()) == PcStatus::Live;
  render_stats();
}
void on_link(Topic, const void*, void*) {
  if (g_root) refresh_presence();
}
void on_env(Topic, const void*, void*) {
  if (!g_root) return;
  render_clock(true);
  render_weather();
}
void on_pcctl(Topic, const void*, void*) {
  if (!g_root) return;
  g_pc_ctl = pc_controls_live();
  render_actions();
}
void on_printer(Topic, const void*, void*) { render_printers(); }

// The shell deletes the page when it is left; everything below is built again on return.
void on_deleted(lv_event_t*) {
  lv_timer_delete(g_tick);
  g_tick = nullptr;
  g_root = nullptr;  // every render checks it before touching the other widgets
}

void create(void* parent) {
  g_root = static_cast<lv_obj_t*>(parent);
  lv_obj_add_event_cb(g_root, on_deleted, LV_EVENT_DELETE, nullptr);

  // Row A: clock (left) and weather (right).
  lv_obj_t* clock = plain(g_root);
  lv_obj_set_size(clock, 160, LV_SIZE_CONTENT);
  lv_obj_set_pos(clock, kM + 2, 0);
  lv_obj_set_flex_flow(clock, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(clock, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  lv_obj_set_style_pad_column(clock, 4, 0);
  g_time = label(clock, &db_font_num44, theme::label());
  g_ampm = label(clock, &db_font_caption, theme::secondary());
  lv_obj_set_style_pad_bottom(g_ampm, 10, 0);  // sit on the digits' baseline
  g_date = label(g_root, &db_font_body, theme::secondary());
  lv_obj_set_pos(g_date, kM + 2, 50);

  lv_obj_t* wx = plain(g_root);
  lv_obj_set_size(wx, 110, 40);
  lv_obj_set_pos(wx, kW - kM - 2 - 110, 8);
  lv_obj_set_flex_flow(wx, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(wx, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(wx, 6, 0);
  g_wx_icon = label(wx, &db_icons_28, theme::label(), ICON_CLOUD);
  g_wx_temp = label(wx, &db_font_title, theme::label());
  g_wx_desc = label(g_root, &db_font_caption, theme::secondary());
  lv_obj_set_width(g_wx_desc, 150);  // the date on the left ends near x 110
  lv_label_set_long_mode(g_wx_desc, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_align(g_wx_desc, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_pos(g_wx_desc, kW - kM - 2 - 150, 53);

  // Row B: CPU / GPU / RAM.
  lv_obj_t* stats = card(kStatsY, kStatsH);
  static const char* const kNames[3] = {"CPU", "GPU", "RAM"};
  constexpr int kCell = kInner / 3;  // 88
  for (int i = 0; i < 3; ++i) {
    const int x = i * kCell + 10;
    lv_obj_t* n = label(stats, &db_font_caption, theme::secondary(), kNames[i]);
    lv_obj_set_pos(n, x, 4);
    g_stats[i].value = label(stats, &db_font_caption, theme::label());
    lv_obj_set_width(g_stats[i].value, kCell - 20 - 28);
    lv_obj_set_style_text_align(g_stats[i].value, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(g_stats[i].value, x + 28, 4);
    g_stats[i].bar = bar(stats, kCell - 20, 4, theme::label());
    lv_obj_set_pos(g_stats[i].bar, x, 22);
  }

  // Row C: printers. The whole card opens the Printers page.
  lv_obj_t* pc = card(kPrintY, kPrintH);
  lv_obj_add_flag(pc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(pc, lv_color_lighten(theme::card(), 30), LV_STATE_PRESSED);
  lv_obj_add_event_cb(pc, on_printers_card, LV_EVENT_CLICKED, nullptr);
  g_lines[0] = make_line(pc, 0, "");
  g_lines[1] = make_line(pc, kLineH, "");
  g_more = label(pc, &db_font_caption, theme::secondary());
  lv_obj_set_width(g_more, 24);
  lv_obj_set_style_text_align(g_more, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(g_more, LV_ALIGN_TOP_RIGHT, -10, kLineH + (kLineH - 15) / 2);

  // Row D: quick actions, then the goal timers.
  for (int i = 0; i < kHomeActions; ++i) {
    Action& a = g_acts[i];
    a.btn = button(kM + i * (kActW + kBtnGap), kActW);
    lv_obj_add_event_cb(a.btn, on_action, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    a.icon = label(a.btn, &db_icons_20, theme::label());
    lv_obj_align(a.icon, LV_ALIGN_TOP_MID, 0, 7);
    a.text = label(a.btn, &db_font_caption, theme::secondary());
    lv_obj_align(a.text, LV_ALIGN_TOP_MID, 0, 31);
  }
  for (int i = 0; i < kGoalTimers; ++i) {
    Timer& t = g_tmrs[i];
    t.btn = button(kTmrX + i * (kTmrW + kBtnGap), kTmrW);
    lv_obj_add_event_cb(t.btn, on_timer, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    t.icon = label(t.btn, &db_icons_20, theme::accent(), ICON_TIMER);
    lv_obj_align(t.icon, LV_ALIGN_TOP_MID, 0, 7);
    t.text = label(t.btn, &db_font_caption, theme::label());
    t.bar = bar(t.btn, kTmrW - 12, 3, theme::label());
    lv_obj_set_style_bg_color(t.bar, lv_color_mix(theme::accent(), theme::card(), LV_OPA_20), LV_PART_MAIN);
    lv_obj_align(t.bar, LV_ALIGN_BOTTOM_MID, 0, -9);
    t.shown_s = -2;  // force the first render
  }

  g_pc_live = pc_presence_status(millis()) == PcStatus::Live;
  g_pc_ctl = pc_controls_live();
  render_clock(true);
  render_weather();
  render_stats();
  render_printers();
  render_actions();
  render_timers();
  g_tick = lv_timer_create(tick, 250, nullptr);
}

}  // namespace

void page_home_register() {
  pc_presence_init();
  bus_subscribe(Topic::PcStats, on_stats, nullptr);
  bus_subscribe(Topic::Link, on_link, nullptr);
  bus_subscribe(Topic::Env, on_env, nullptr);
  bus_subscribe(Topic::PcCtl, on_pcctl, nullptr);
  bus_subscribe(Topic::Printer, on_printer, nullptr);
  registry_add(PageInfo{"home", "Home", 0xE0F5 /* house */, 5, create, nullptr, nullptr});
}
