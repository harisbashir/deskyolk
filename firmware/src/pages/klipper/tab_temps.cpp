// Temps tab: nozzle and bed targets, PREHEAT_* presets, Cooldown.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <strings.h>

#include "format.h"
#include "pages/klipper/klipper_view.h"
#include "ui/theme.h"
#include "ui/widgets/stepper.h"

namespace {
constexpr int kMaxPresets = 6;
constexpr int kNameLen = 32;

lv_obj_t* g_nozzle = nullptr;
lv_obj_t* g_nozzle_now = nullptr;
lv_obj_t* g_bed = nullptr;
lv_obj_t* g_bed_now = nullptr;
lv_obj_t* g_presets = nullptr;
lv_obj_t* g_loading = nullptr;

// Macro list survives tab switches; fetched once per printer.
char g_preset_names[kMaxPresets][kNameLen];
int g_preset_count = 0;
bool g_has_cooldown = false;
int g_macros_slot = -1;  // printer the presets above belong to
bool macros_loaded() { return g_macros_slot == sv_slot(); }

void set_heater(const char* heater, float v) {
  char g[80];
  snprintf(g, sizeof g, "SET_HEATER_TEMPERATURE HEATER=%s TARGET=%d", heater, static_cast<int>(lroundf(v)));
  sv_gcode(g);
}
void on_nozzle(float v, void*) { set_heater("extruder", v); }
void on_bed(float v, void*) { set_heater("heater_bed", v); }

void on_preset(lv_event_t* e) {
  const int i = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  if (i >= 0 && i < g_preset_count) sv_gcode(g_preset_names[i]);
}

void on_cooldown(lv_event_t*) { sv_gcode(g_has_cooldown ? "COOLDOWN" : "TURN_OFF_HEATERS"); }

void build_presets() {
  if (!g_presets) return;
  lv_obj_clean(g_presets);
  g_loading = nullptr;
  for (int i = 0; i < g_preset_count; ++i) {
    char label[24];
    macro_label(g_preset_names[i], "PREHEAT_", label, sizeof label);
    lv_obj_t* b = sv_button(g_presets, ICON_FLAME, label, theme::control(), on_preset,
                            reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    lv_obj_set_width(b, 120);
  }
  lv_obj_t* c = sv_button(g_presets, nullptr, "Cooldown", theme::control(), on_cooldown);
  lv_obj_set_width(c, 120);
}

void on_macros(const char* const* names, size_t n) {
  g_preset_count = 0;
  g_has_cooldown = false;
  for (size_t i = 0; i < n; ++i) {
    if (strcasecmp(names[i], "COOLDOWN") == 0) g_has_cooldown = true;
    if (strncasecmp(names[i], "PREHEAT_", 8) == 0 && names[i][8] && g_preset_count < kMaxPresets) {
      strlcpy(g_preset_names[g_preset_count++], names[i], kNameLen);
    }
  }
  g_macros_slot = sv_slot();
  build_presets();
}

lv_obj_t* heater_row(lv_obj_t* body, const char* name, lv_obj_t** now_label) {
  lv_obj_t* r = sv_row(body);
  lv_obj_t* col = lv_obj_create(r);
  lv_obj_remove_style_all(col);
  lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);
  sv_label(col, &db_font_body, theme::label(), name);
  *now_label = sv_label(col, &db_font_caption, theme::secondary());
  return r;
}

void create(lv_obj_t* body) {
  g_nozzle = stepper_create(heater_row(body, "Nozzle", &g_nozzle_now), "°", 5, 0, 300, on_nozzle, nullptr);
  g_bed = stepper_create(heater_row(body, "Bed", &g_bed_now), "°", 5, 0, 120, on_bed, nullptr);

  sv_label(body, &db_font_caption, theme::secondary(), "Presets");
  g_presets = lv_obj_create(body);
  lv_obj_remove_style_all(g_presets);
  lv_obj_set_size(g_presets, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(g_presets, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_column(g_presets, theme::kGap, 0);
  lv_obj_set_style_pad_row(g_presets, theme::kGap, 0);
  lv_obj_remove_flag(g_presets, LV_OBJ_FLAG_SCROLLABLE);
  if (macros_loaded()) {
    build_presets();
  } else {
    g_loading = sv_label(g_presets, &db_font_caption, theme::secondary(), "Loading presets…");
    sv_list_macros(on_macros);
  }
}

void update(const KlipperState& s) {
  if (!g_nozzle) return;
  const PrinterState& p = s.printer;
  char buf[32], t[12];
  format_temp(p.nozzle, t, sizeof t);
  snprintf(buf, sizeof buf, "Now %s", t);
  sv_text(g_nozzle_now, buf);
  format_temp(p.bed, t, sizeof t);
  snprintf(buf, sizeof buf, "Now %s", t);
  sv_text(g_bed_now, buf);
  stepper_set(g_nozzle, p.nozzle_target);
  stepper_set(g_bed, p.bed_target);
  // Macro list failed to arrive (offline at open): try again once Klipper is ready.
  if (!macros_loaded() && g_loading && canCommand(p).ok) {
    static uint32_t last = 0;
    if (lv_tick_elaps(last) > 10000) {
      last = lv_tick_get();
      sv_list_macros(on_macros);
    }
  }
}

void destroy() { g_nozzle = g_nozzle_now = g_bed = g_bed_now = g_presets = g_loading = nullptr; }
}  // namespace

const KlipperTab kTabTemps{"Temps", create, update, destroy};
