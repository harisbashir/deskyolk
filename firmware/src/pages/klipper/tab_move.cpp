// Move tab: homing, jog pad with 0.1/1/10 mm steps, extrude/retract, motors off.
// Blocked while printing or paused; every command re-checks the newest state.
#include <cstdio>
#include <cstring>

#include "pages/klipper/klipper_view.h"
#include "ui/theme.h"
#include "ui/widgets/confirm_sheet.h"

namespace {
constexpr float kSteps[] = {0.1f, 1.0f, 10.0f};
constexpr const char* kStepLabels[] = {"0.1", "1", "10"};
constexpr int kCell = theme::kTouchMin;

enum Jog : intptr_t { XMinus, XPlus, YMinus, YPlus, ZMinus, ZPlus };

lv_obj_t* g_reason = nullptr;
lv_obj_t* g_step_btns[3] = {};
lv_obj_t* g_jog_parts[3] = {};  // home row, pad, step row: dimmed together
lv_obj_t* g_extrude_row = nullptr;
lv_obj_t* g_extrude[2] = {};
int g_step = 1;
char g_home_axis = 0;  // pending home prompt

void dim(lv_obj_t* o, bool on) {
  if (o) lv_obj_set_style_opa(o, on ? LV_OPA_COVER : LV_OPA_40, 0);
}

void send_home(const char* axes) {
  if (!sv_allowed(canJog(sv_state().printer))) return;
  char g[16];
  snprintf(g, sizeof g, axes[0] ? "G28 %s" : "G28", axes);
  sv_gcode(g);
}

void on_home(lv_event_t* e) { send_home(static_cast<const char*>(lv_event_get_user_data(e))); }

void on_home_confirmed(void*) {
  const char axes[2] = {g_home_axis == 'Z' ? '\0' : g_home_axis, '\0'};
  send_home(axes);
}

bool homed(const PrinterState& p, char axis) {
  return axis == 'X' ? p.homed_x : axis == 'Y' ? p.homed_y : p.homed_z;
}

void on_jog(lv_event_t* e) {
  const PrinterState& p = sv_state().printer;
  if (!sv_allowed(canJog(p))) return;
  const auto j = static_cast<Jog>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  const char axis = j <= XPlus ? 'X' : j <= YPlus ? 'Y' : 'Z';
  if (!homed(p, axis)) {
    g_home_axis = axis;
    // Klipper's safe Z homing needs X and Y first, so Z offers Home All.
    if (axis == 'Z') {
      confirm_sheet_show("Home All First?", "The printer doesn't know where Z is yet.", "Home All", false,
                         on_home_confirmed, nullptr);
    } else {
      char title[24], body[64], btn[12];
      snprintf(title, sizeof title, "Home %c First?", axis);
      snprintf(body, sizeof body, "The printer doesn't know where %c is yet.", axis);
      snprintf(btn, sizeof btn, "Home %c", axis);
      confirm_sheet_show(title, body, btn, false, on_home_confirmed, nullptr);
    }
    return;
  }
  const float d = (j == XMinus || j == YMinus || j == ZMinus) ? -kSteps[g_step] : kSteps[g_step];
  char g[48];
  snprintf(g, sizeof g, "G91\nG1 %c%.1f F%d\nG90", axis, d, axis == 'Z' ? 600 : 6000);
  sv_gcode(g);
}

void on_extrude(lv_event_t* e) {
  if (!sv_allowed(canExtrude(sv_state().printer))) return;
  sv_gcode(lv_event_get_user_data(e) ? "M83\nG1 E10 F300" : "M83\nG1 E-10 F300");
}

void on_motors_off(lv_event_t*) {
  if (sv_allowed(canJog(sv_state().printer))) sv_gcode("M84");
}

void style_steps() {
  for (int i = 0; i < 3; ++i) {
    lv_obj_set_style_bg_color(g_step_btns[i], i == g_step ? theme::accent() : theme::control(), 0);
  }
}

void on_step(lv_event_t* e) {
  g_step = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  style_steps();
}

lv_obj_t* cell(lv_obj_t* parent, const char* icon, const char* text, lv_event_cb_t cb, intptr_t user) {
  lv_obj_t* b = sv_button(parent, icon, text, theme::control(), cb, reinterpret_cast<void*>(user));
  lv_obj_set_style_pad_hor(b, 0, 0);
  lv_obj_set_size(b, kCell, kCell);
  return b;
}

lv_obj_t* bare(lv_obj_t* parent) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

void create(lv_obj_t* body) {
  g_reason = sv_label(body, &db_font_caption, theme::warning());
  lv_obj_add_flag(g_reason, LV_OBJ_FLAG_HIDDEN);

  // Home All · X · Y · Z
  lv_obj_t* home = sv_row(body);
  lv_obj_t* all = sv_button(home, nullptr, "Home All", theme::control(), on_home, const_cast<char*>(""));
  lv_obj_set_flex_grow(all, 1);
  lv_obj_set_style_pad_hor(all, 6, 0);
  static const char* kAxes[] = {"X", "Y", "Z"};
  for (const char* a : kAxes) {
    lv_obj_t* b = sv_button(home, nullptr, a, theme::control(), on_home, const_cast<char*>(a));
    lv_obj_set_style_pad_hor(b, 0, 0);
    lv_obj_set_width(b, kCell);
  }
  g_jog_parts[0] = home;

  // Step picker: distance per jog tap.
  lv_obj_t* steps = sv_row(body);
  sv_label(steps, &db_font_body, theme::secondary(), "Step (mm)");
  for (int i = 0; i < 3; ++i) {
    lv_obj_t* b = sv_button(steps, nullptr, kStepLabels[i], theme::control(), on_step,
                            reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    lv_obj_set_style_pad_hor(b, 0, 0);
    lv_obj_set_width(b, 48);
    g_step_btns[i] = b;
  }
  style_steps();

  // Jog pad: XY cross on the left, Z up/down on the right.
  lv_obj_t* pad = bare(body);
  const int g = theme::kGap;
  lv_obj_set_size(pad, LV_PCT(100), 3 * kCell + 2 * g);
  struct { const char* icon; Jog j; int col, row; } keys[] = {
      {ICON_UP, YPlus, 1, 0}, {ICON_LEFT, XMinus, 0, 1}, {ICON_RIGHT, XPlus, 2, 1}, {ICON_DOWN, YMinus, 1, 2}};
  for (auto& k : keys) {
    lv_obj_t* b = cell(pad, k.icon, nullptr, on_jog, k.j);
    lv_obj_set_pos(b, k.col * (kCell + g), k.row * (kCell + g));
  }
  lv_obj_t* xy = sv_label(pad, &db_font_caption, theme::secondary(), "XY");
  lv_obj_set_size(xy, kCell, kCell);
  lv_obj_set_style_text_align(xy, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_pad_top(xy, 13, 0);
  lv_obj_set_pos(xy, kCell + g, kCell + g);

  const int zw = 96;
  lv_obj_t* zup = sv_button(pad, ICON_UP, "Z", theme::control(), on_jog, reinterpret_cast<void*>(ZPlus));
  lv_obj_set_size(zup, zw, kCell);
  lv_obj_align(zup, LV_ALIGN_TOP_RIGHT, 0, 0);
  lv_obj_t* zdn = sv_button(pad, ICON_DOWN, "Z", theme::control(), on_jog, reinterpret_cast<void*>(ZMinus));
  lv_obj_set_size(zdn, zw, kCell);
  lv_obj_align(zdn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  g_jog_parts[1] = pad;
  g_jog_parts[2] = steps;

  // Extruder: 10 mm at 5 mm/s.
  lv_obj_t* ext = sv_row(body);
  g_extrude[0] = sv_button(ext, ICON_DOWN, "Extrude", theme::control(), on_extrude, reinterpret_cast<void*>(1));
  g_extrude[1] = sv_button(ext, ICON_UP, "Retract", theme::control(), on_extrude, nullptr);
  lv_obj_set_flex_grow(g_extrude[0], 1);
  lv_obj_set_flex_grow(g_extrude[1], 1);
  g_extrude_row = ext;

  lv_obj_t* off = sv_button(body, nullptr, "Motors Off", theme::control(), on_motors_off);
  lv_obj_set_width(off, LV_PCT(100));
}

void update(const KlipperState& s) {
  if (!g_reason) return;
  const Verdict jog = canJog(s.printer);
  const Verdict ext = canExtrude(s.printer);
  const char* reason = !jog.ok ? jog.reason : !ext.ok ? "Extrude and retract need the nozzle at 170°." : nullptr;
  if (reason) {
    sv_text(g_reason, reason);
    lv_obj_remove_flag(g_reason, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(g_reason, LV_OBJ_FLAG_HIDDEN);
  }
  for (lv_obj_t* o : g_jog_parts) dim(o, jog.ok);
  dim(g_extrude_row, ext.ok);
}

void destroy() {
  g_reason = g_extrude_row = nullptr;
  memset(g_step_btns, 0, sizeof g_step_btns);
  memset(g_jog_parts, 0, sizeof g_jog_parts);
  memset(g_extrude, 0, sizeof g_extrude);
}
}  // namespace

const KlipperTab kTabMove{"Move", create, update, destroy};
