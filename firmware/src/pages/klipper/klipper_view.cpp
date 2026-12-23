#include "pages/klipper/klipper_view.h"

#include <cstdio>
#include <cstring>

#include "bus.h"
#include "services/printers.h"
#include "ui/shell.h"
#include "ui/theme.h"
#include "ui/widgets/banner.h"
#include "ui/widgets/confirm_sheet.h"
#include "ui/widgets/hold_button.h"
#include "ui/widgets/state_view.h"

namespace {

const KlipperTab* const kTabs[] = {&kTabStatus, &kTabTemps, &kTabMove, &kTabMacros, &kTabFiles};
constexpr int kTabCount = sizeof kTabs / sizeof kTabs[0];
constexpr int kHeaderH = 40, kSegH = 40, kBodyY = kHeaderH + kSegH + 8;

int g_slot = 0;      // the printer this view controls…
uint32_t g_gen = 0;  // …identified by its generation: another printer in the slot closes the view
lv_obj_t* g_view = nullptr;
lv_obj_t* g_title = nullptr;
lv_obj_t* g_menu = nullptr;  // ⋯ popover backdrop on the top layer
lv_obj_t* g_segs[kTabCount] = {};
lv_obj_t* g_body = nullptr;
lv_obj_t* g_state = nullptr;
lv_timer_t* g_tick = nullptr;
int g_tab = -1;
uint32_t g_banner_seen = 0;
char g_state_text[96] = "";
int g_state_kind = -1;

void select_tab(int index);

void close_menu() {
  if (g_menu) lv_obj_delete(g_menu);
  g_menu = nullptr;
}

void on_back(lv_event_t*) { shell_pop(); }

// The printer's name, up to 150 px; a content-sized LONG_DOT label collapses, so size it.
void set_title() {
  const char* name = printers().slots[g_slot].name;
  lv_point_t sz;
  lv_text_get_size(&sz, name, &db_font_body, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  lv_obj_set_size(g_title, sz.x < 150 ? sz.x + 1 : 150, lv_font_get_line_height(&db_font_body));
  lv_label_set_text(g_title, name);
}

// Works in any Klipper state (that's when it's needed), so only the link is checked.
void on_estop(void*) {
  if (sv_call("printer.emergency_stop", "{}")) {
    banner_show("Emergency stop sent", theme::destructive(), 5000);
  } else {
    banner_show("Printer isn't connected", theme::destructive(), 4000);
  }
}

void on_restart_confirmed(void*) {
  if (!sv_call("printer.firmware_restart", "{}")) banner_show("Printer isn't connected", theme::destructive(), 4000);
}

void on_restart(lv_event_t*) {
  close_menu();
  confirm_sheet_show("Restart Firmware?", "Klipper and the printer's board restart. A running print stops.",
                     "Restart", true, on_restart_confirmed, nullptr);
}

void on_menu_backdrop(lv_event_t* e) {
  if (lv_event_get_target(e) == lv_event_get_current_target(e)) close_menu();
}

void on_more(lv_event_t*) {
  if (g_menu) return;
  g_menu = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(g_menu);
  lv_obj_set_size(g_menu, LV_PCT(100), LV_PCT(100));
  lv_obj_add_flag(g_menu, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(g_menu, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(g_menu, on_menu_backdrop, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* card = lv_obj_create(g_menu);
  lv_obj_remove_style_all(card);
  lv_obj_add_style(card, theme::card_style(), 0);
  lv_obj_set_style_bg_color(card, theme::control(), 0);
  lv_obj_set_style_pad_all(card, 4, 0);
  lv_obj_set_style_shadow_width(card, 16, 0);
  lv_obj_set_style_shadow_opa(card, LV_OPA_60, 0);
  lv_obj_set_size(card, 180, LV_SIZE_CONTENT);
  lv_obj_align(card, LV_ALIGN_TOP_RIGHT, -theme::kGap, kHeaderH);
  lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t* item = sv_button(card, ICON_REFRESH, "Firmware Restart", theme::control(), on_restart);
  lv_obj_set_width(item, LV_PCT(100));
  lv_obj_set_flex_align(item, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
}

void on_seg(lv_event_t* e) { select_tab(static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)))); }

void on_view_deleted(lv_event_t*) {
  if (g_tab >= 0) kTabs[g_tab]->destroy();
  close_menu();
  if (g_tick) lv_timer_delete(g_tick);
  g_tick = nullptr;
  g_view = g_body = g_state = g_title = nullptr;
  memset(g_segs, 0, sizeof g_segs);
  g_tab = -1;
  g_state_kind = -1;
  banner_hide();
}

void update_state_view(const KlipperState& s) {
  ViewState kind = ViewState::Live;
  char text[96] = "";
  const PrinterState& p = s.printer;
  if (!s.configured) {
    kind = ViewState::Unavailable;
    snprintf(text, sizeof text, "Add the printer's address in DeskYolk on your PC.");
  } else if (p.phase == PrintPhase::Offline) {
    kind = ViewState::Unavailable;
    snprintf(text, sizeof text, "The printer is off or out of reach.\nCheck that it's powered on.");
  } else if (p.phase == PrintPhase::Startup) {
    kind = ViewState::Connecting;
    snprintf(text, sizeof text, "Klipper is starting…");
  } else if (p.phase == PrintPhase::Error) {
    kind = ViewState::Unavailable;
    snprintf(text, sizeof text, "%s", p.message[0] ? p.message : "Klipper reported an error.");
  }
  if (static_cast<int>(kind) == g_state_kind && strcmp(text, g_state_text) == 0) return;
  g_state_kind = static_cast<int>(kind);
  strlcpy(g_state_text, text, sizeof g_state_text);
  state_view_set(g_state, kind, text);
}

void render(const KlipperState& s) {
  if (!g_view) return;
  update_state_view(s);
  if (g_tab >= 0) kTabs[g_tab]->update(s);
}

bool slot_is_klipper() {
  const PrinterList& l = printers();
  return g_slot < l.count && l.slots[g_slot].kind == PrinterKind::Klipper;
}

// Still the printer the view was opened for (not merely a Klipper printer in the same slot).
bool same_printer() { return slot_is_klipper() && moonraker_generation(g_slot) == g_gen; }

void on_printer(Topic, const void* payload, void*) {
  const uint8_t slot = static_cast<const PrinterEvent*>(payload)->slot;
  if (!g_view) return;
  if (slot == kAllPrinters) {
    // The list changed under us. If the slot now holds another printer (reordered,
    // readdressed, removed), leave: its files, macros and any open confirmation
    // belong to the old one, and nothing here may act on the new one.
    if (!same_printer()) {
      confirm_sheet_dismiss();
      shell_pop();
      return;
    }
    set_title();
  } else if (slot != g_slot) {
    return;
  }
  const KlipperState& s = sv_state();
  if (s.banner_seq != g_banner_seen) {
    g_banner_seen = s.banner_seq;
    if (g_view && s.banner[0]) banner_show(s.banner, theme::destructive(), 8000);
  }
  render(s);
}

// Time-outs ("Pausing…", a lost macro list) must run out even if the printer goes quiet.
void on_tick(lv_timer_t*) { render(sv_state()); }

void style_seg(int i, bool selected) {
  lv_obj_set_style_bg_opa(g_segs[i], selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
  lv_obj_set_style_text_color(lv_obj_get_child(g_segs[i], 0), selected ? theme::label() : theme::secondary(), 0);
}

void select_tab(int index) {
  if (index == g_tab || index < 0 || index >= kTabCount) return;
  if (g_tab >= 0) {
    kTabs[g_tab]->destroy();
    style_seg(g_tab, false);
  }
  lv_obj_clean(g_body);
  lv_obj_scroll_to_y(g_body, 0, LV_ANIM_OFF);
  g_tab = index;
  style_seg(index, true);
  kTabs[index]->create(g_body);
  kTabs[index]->update(sv_state());
}

}  // namespace

lv_obj_t* sv_label(lv_obj_t* parent, const lv_font_t* font, lv_color_t color, const char* text) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, color, 0);
  lv_label_set_text(l, text ? text : "");
  return l;
}

void sv_text(lv_obj_t* label, const char* text) {
  if (!label) return;
  if (strcmp(lv_label_get_text(label), text) != 0) lv_label_set_text(label, text);
}

lv_obj_t* sv_button(lv_obj_t* parent, const char* icon, const char* text, lv_color_t bg, lv_event_cb_t cb,
                    void* user) {
  lv_obj_t* b = lv_obj_create(parent);
  lv_obj_remove_style_all(b);
  lv_obj_add_style(b, theme::button_style(), 0);
  lv_obj_set_style_bg_color(b, bg, 0);
  lv_obj_add_style(b, theme::button_pressed_style(), LV_STATE_PRESSED);
  lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
  lv_obj_set_height(b, theme::kTouchMin);
  lv_obj_set_style_pad_hor(b, 10, 0);
  lv_obj_set_style_pad_column(b, 6, 0);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
  if (icon) {
    lv_obj_t* i = lv_label_create(b);
    lv_obj_set_style_text_font(i, &db_icons_20, 0);
    lv_label_set_text(i, icon);
  }
  if (text) {
    // Semibold on coloured fills keeps white text ≥ 3:1 (accent 4.7:1, red 5.0:1 at any size).
    lv_obj_t* l = lv_label_create(b);
    lv_obj_set_style_text_font(l, &db_font_headline, 0);
    lv_label_set_text(l, text);
  }
  return b;
}

void sv_button_text(lv_obj_t* button, const char* text) {
  const uint32_t n = lv_obj_get_child_count(button);
  if (n > 0) sv_text(lv_obj_get_child(button, n - 1), text);
}

void sv_enable(lv_obj_t* obj, bool on) {
  if (!obj) return;
  if (on) lv_obj_remove_state(obj, LV_STATE_DISABLED);
  else lv_obj_add_state(obj, LV_STATE_DISABLED);
}

lv_obj_t* sv_row(lv_obj_t* parent) {
  lv_obj_t* r = lv_obj_create(parent);
  lv_obj_remove_style_all(r);
  lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(r, theme::kGap, 0);
  lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  return r;
}

bool sv_allowed(Verdict v) {
  if (v.ok) return true;
  banner_show(v.reason, theme::control(), 3000);
  return false;
}

void sv_gcode(const char* script) {
  if (!same_printer()) return;
  if (!sv_allowed(canCommand(sv_state().printer))) return;
  if (!moonraker_gcode(g_slot, script)) banner_show("Printer isn't connected", theme::destructive(), 4000);
}

int sv_slot() { return g_slot; }
const KlipperState& sv_state() { return moonraker_state(g_slot); }
bool sv_call(const char* method, const char* params_json) {
  return same_printer() && moonraker_call(g_slot, method, params_json);
}
void sv_list_files(void (*cb)(const FileEntry*, size_t)) {
  if (same_printer()) moonraker_list_files(g_slot, cb);
}
void sv_list_macros(void (*cb)(const char* const*, size_t)) {
  if (same_printer()) moonraker_list_macros(g_slot, cb);
}

void klipper_view_init() { bus_subscribe(Topic::Printer, on_printer, nullptr); }

void klipper_view_open(int slot) {
  if (g_view) return;
  g_slot = slot;
  if (!slot_is_klipper()) return;
  g_gen = moonraker_generation(slot);
  moonraker_drop_callbacks();  // a list still on its way for another printer
  g_banner_seen = sv_state().banner_seq;  // only banners from now on
  g_view = lv_obj_create(shell_content());
  lv_obj_remove_style_all(g_view);
  lv_obj_remove_flag(g_view, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(g_view, theme::bg(), 0);
  lv_obj_set_style_bg_opa(g_view, LV_OPA_COVER, 0);
  lv_obj_add_event_cb(g_view, on_view_deleted, LV_EVENT_DELETE, nullptr);
  shell_push(g_view);

  // Header: back to Printers on the left; E-Stop and ⋯ on the right.
  lv_obj_t* back = lv_obj_create(g_view);
  lv_obj_remove_style_all(back);
  lv_obj_set_size(back, LV_SIZE_CONTENT, kHeaderH);
  lv_obj_set_style_pad_right(back, 8, 0);
  lv_obj_set_pos(back, 0, 0);
  lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(back, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(back, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(back, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_left(back, 4, 0);
  lv_obj_set_style_text_color(back, theme::accent(), 0);
  lv_obj_set_style_opa(back, LV_OPA_60, LV_STATE_PRESSED);
  lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* chev = lv_label_create(back);
  lv_obj_set_style_text_font(chev, &db_icons_20, 0);
  lv_label_set_text(chev, ICON_BACK);
  // The printer's name, so it's clear which one these controls drive.
  g_title = lv_label_create(back);
  lv_obj_set_style_text_font(g_title, &db_font_body, 0);
  lv_label_set_long_mode(g_title, LV_LABEL_LONG_DOT);
  set_title();

  // ⋯ (Firmware Restart) at the edge, hold-to-stop beside it: away from Back.
  lv_obj_t* more = sv_button(g_view, ICON_MORE, nullptr, theme::control(), on_more);
  lv_obj_set_style_pad_hor(more, 0, 0);
  lv_obj_set_size(more, theme::kTouchMin, theme::kTouchMin - 4);
  lv_obj_align(more, LV_ALIGN_TOP_RIGHT, -theme::kGap, 2);
  // Compact: red stop glyph only. A short tap explains it; holding 1.5 s fires it.
  lv_obj_t* stop = hold_button_create(g_view, nullptr, 1500, on_estop, nullptr, ICON_STOP,
                                      "Hold the red stop button for 1.5 s to emergency-stop the printer");
  lv_obj_set_size(stop, theme::kTouchMin + 8, theme::kTouchMin - 4);
  lv_obj_align_to(stop, more, LV_ALIGN_OUT_LEFT_MID, -theme::kGap, 0);

  // Segmented control.
  lv_obj_t* seg = lv_obj_create(g_view);
  lv_obj_remove_style_all(seg);
  lv_obj_set_size(seg, theme::kContentWidth - 2 * theme::kGap, kSegH);
  lv_obj_set_pos(seg, theme::kGap, kHeaderH);
  lv_obj_set_style_bg_color(seg, theme::card(), 0);
  lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(seg, 10, 0);
  lv_obj_set_style_pad_all(seg, 2, 0);
  lv_obj_set_flex_flow(seg, LV_FLEX_FLOW_ROW);
  lv_obj_remove_flag(seg, LV_OBJ_FLAG_SCROLLABLE);
  for (int i = 0; i < kTabCount; ++i) {
    lv_obj_t* s = lv_obj_create(seg);
    lv_obj_remove_style_all(s);
    lv_obj_set_height(s, LV_PCT(100));
    lv_obj_set_flex_grow(s, 1);
    lv_obj_set_style_radius(s, 8, 0);
    lv_obj_set_style_bg_color(s, theme::control(), 0);
    lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s, on_seg, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    lv_obj_t* l = sv_label(s, &db_font_caption, theme::secondary(), kTabs[i]->title);
    lv_obj_center(l);
    g_segs[i] = s;
    style_seg(i, false);
  }

  // Body.
  g_body = lv_obj_create(g_view);
  lv_obj_remove_style_all(g_body);
  lv_obj_set_size(g_body, theme::kContentWidth, 240 - kBodyY);
  lv_obj_set_pos(g_body, 0, kBodyY);
  lv_obj_set_style_pad_hor(g_body, 12, 0);
  lv_obj_set_style_pad_bottom(g_body, 12, 0);
  lv_obj_set_style_pad_row(g_body, 10, 0);
  lv_obj_set_flex_flow(g_body, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(g_body, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(g_body, LV_SCROLLBAR_MODE_ACTIVE);

  // Covers header-less area below the segmented control when the printer can't take commands.
  lv_obj_t* cover = lv_obj_create(g_view);
  lv_obj_remove_style_all(cover);
  lv_obj_set_size(cover, theme::kContentWidth, 240 - kBodyY);
  lv_obj_set_pos(cover, 0, kBodyY);
  lv_obj_remove_flag(cover, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(cover, LV_OBJ_FLAG_CLICKABLE);
  g_state = state_view_create(cover);
  g_state_kind = -1;

  select_tab(0);
  render(sv_state());
  g_tick = lv_timer_create(on_tick, 1000, nullptr);
}
