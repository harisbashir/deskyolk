// Printers overview: one card per printer in the PC app's list (up to six),
// two side by side, scrolling down a row at a time. Klipper cards open the
// control view; Bambu cards are cloud status only. Also drives the rail's
// print pill.
#include <lvgl.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "bus.h"
#include "format.h"
#include "page_registry.h"
#include "pages/pages.h"
#include "pages/klipper/klipper_view.h"
#include "services/bambu.h"
#include "services/moonraker.h"
#include "services/printers.h"
#include "ui/shell.h"
#include "pages/printer_status.h"
#include "ui/theme.h"
#include "ui/widgets/ring_gauge.h"

namespace {
constexpr int kCardW = (theme::kContentWidth - 3 * theme::kGap) / 2;  // 124
constexpr int kCardH = 240 - 2 * theme::kGap;
constexpr const char* kBambuNote = "Via PC app \xC2\xB7 read-only";

struct Card {
  lv_obj_t* root;
  lv_obj_t* dot;
  lv_obj_t* status;
  lv_obj_t* detail;  // filename or the "not set up" sentence
  lv_obj_t* live;    // ring row + temps, dimmed when offline
  lv_obj_t* ring;
  lv_obj_t* pct;
  lv_obj_t* left;
  lv_obj_t* layer;
  lv_obj_t* nozzle;
  lv_obj_t* bed;
  lv_obj_t* footer;
  lv_obj_t* swatch;  // Bambu: loaded filament colour
  lv_obj_t* note;    // Bambu: "Via PC app · read-only" or the HMS error
};

lv_obj_t* g_root = nullptr;
lv_obj_t* g_list = nullptr;  // scrolling grid of cards
Card g_cards[kMaxPrinters]{};
int32_t g_scroll = 0;  // where the list was when the page was left

lv_obj_t* text(lv_obj_t* parent, const lv_font_t* font, lv_color_t color, const char* s = "") {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, color, 0);
  lv_label_set_text(l, s);
  return l;
}

void set_text(lv_obj_t* l, const char* s) {
  if (l && strcmp(lv_label_get_text(l), s) != 0) lv_label_set_text(l, s);
}

void show(lv_obj_t* o, bool on) {
  if (!o) return;
  if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

lv_obj_t* column(lv_obj_t* parent) {
  lv_obj_t* c = lv_obj_create(parent);
  lv_obj_remove_style_all(c);
  lv_obj_set_size(c, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(c, 4, 0);
  lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
  return c;
}

int slot_of(lv_event_t* e) { return static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))); }

void on_klipper_card(lv_event_t* e) {
  const int slot = slot_of(e);
  if (moonraker_state(slot).configured) klipper_view_open(slot);
}

Card make_card(lv_obj_t* parent, const char* name) {
  Card c{};
  c.root = lv_obj_create(parent);
  lv_obj_remove_style_all(c.root);
  lv_obj_add_style(c.root, theme::card_style(), 0);
  lv_obj_set_size(c.root, kCardW, kCardH);
  lv_obj_set_flex_flow(c.root, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(c.root, 4, 0);
  lv_obj_remove_flag(c.root, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t* title = text(c.root, &db_font_headline, theme::label(), name);
  lv_obj_set_width(title, LV_PCT(100));
  lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
  lv_obj_t* srow = lv_obj_create(c.root);
  lv_obj_remove_style_all(srow);
  lv_obj_set_size(srow, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(srow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(srow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(srow, 6, 0);
  lv_obj_remove_flag(srow, LV_OBJ_FLAG_CLICKABLE);
  c.dot = lv_obj_create(srow);
  lv_obj_remove_style_all(c.dot);
  lv_obj_set_size(c.dot, 8, 8);
  lv_obj_set_style_radius(c.dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(c.dot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(c.dot, theme::secondary(), 0);
  c.status = text(srow, &db_font_caption, theme::label());

  c.detail = text(c.root, &db_font_caption, theme::secondary());
  lv_obj_set_width(c.detail, LV_PCT(100));
  return c;
}

void add_live(Card& c) {
  c.live = column(c.root);
  lv_obj_t* ringrow = lv_obj_create(c.live);
  lv_obj_remove_style_all(ringrow);
  lv_obj_set_size(ringrow, LV_PCT(100), 52);
  lv_obj_remove_flag(ringrow, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(ringrow, LV_OBJ_FLAG_CLICKABLE);
  c.ring = ring_gauge_create(ringrow, 52);
  lv_obj_align(c.ring, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_remove_flag(c.ring, LV_OBJ_FLAG_CLICKABLE);
  c.pct = text(c.ring, &db_font_caption, theme::label());
  lv_obj_center(c.pct);
  lv_obj_t* side = lv_obj_create(ringrow);
  lv_obj_remove_style_all(side);
  lv_obj_set_size(side, 50, LV_SIZE_CONTENT);
  lv_obj_align(side, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_set_flex_flow(side, LV_FLEX_FLOW_COLUMN);
  lv_obj_remove_flag(side, LV_OBJ_FLAG_CLICKABLE);
  c.left = text(side, &db_font_caption, theme::label());
  c.layer = text(side, &db_font_caption, theme::secondary());
  c.nozzle = text(c.live, &db_font_caption, theme::label());
  c.bed = text(c.live, &db_font_caption, theme::label());
}

lv_obj_t* spacer(lv_obj_t* parent) {
  lv_obj_t* sp = lv_obj_create(parent);
  lv_obj_remove_style_all(sp);
  lv_obj_set_width(sp, 1);
  lv_obj_set_flex_grow(sp, 1);
  lv_obj_remove_flag(sp, LV_OBJ_FLAG_CLICKABLE);
  return sp;
}

void build_klipper(Card& c, int slot) {
  lv_label_set_long_mode(c.detail, LV_LABEL_LONG_DOT);
  add_live(c);
  spacer(c.root);
  void* user = reinterpret_cast<void*>(static_cast<intptr_t>(slot));
  c.footer = lv_obj_create(c.root);
  lv_obj_remove_style_all(c.footer);
  lv_obj_add_style(c.footer, theme::button_style(), 0);
  lv_obj_add_style(c.footer, theme::button_pressed_style(), LV_STATE_PRESSED);
  lv_obj_set_size(c.footer, LV_PCT(100), theme::kTouchMin);
  lv_obj_remove_flag(c.footer, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(c.footer, on_klipper_card, LV_EVENT_CLICKED, user);
  lv_obj_t* fl = text(c.footer, &db_font_body, theme::label(), "Controls");
  lv_obj_align(fl, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_t* fi = text(c.footer, &db_icons_20, theme::secondary(), ICON_FORWARD);
  lv_obj_align(fi, LV_ALIGN_RIGHT_MID, -6, 0);
  // The whole card opens the control view too.
  lv_obj_add_flag(c.root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(c.root, on_klipper_card, LV_EVENT_CLICKED, user);
}

void build_bambu(Card& c) {
  lv_label_set_long_mode(c.detail, LV_LABEL_LONG_WRAP);
  add_live(c);
  spacer(c.root);
  lv_obj_t* frow = lv_obj_create(c.root);
  lv_obj_remove_style_all(frow);
  lv_obj_set_size(frow, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(frow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(frow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(frow, 6, 0);
  lv_obj_remove_flag(frow, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(frow, LV_OBJ_FLAG_CLICKABLE);
  c.swatch = lv_obj_create(frow);
  lv_obj_remove_style_all(c.swatch);
  lv_obj_set_size(c.swatch, 12, 12);
  lv_obj_set_style_radius(c.swatch, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(c.swatch, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(c.swatch, 1, 0);
  lv_obj_set_style_border_color(c.swatch, theme::secondary(), 0);  // black filament stays visible
  c.note = text(frow, &db_font_caption, theme::secondary(), kBambuNote);
  lv_obj_set_flex_grow(c.note, 1);
  lv_label_set_long_mode(c.note, LV_LABEL_LONG_WRAP);
}

// A kind this firmware can show but not drive yet.
void build_unsupported(Card& c) {
  lv_label_set_long_mode(c.detail, LV_LABEL_LONG_WRAP);
  set_text(c.status, "Not supported yet");
  set_text(c.detail, "A later DeskYolk update adds this printer type.");
}

void render(int slot);

// Builds one card per printer; called on create and whenever the list changes.
void rebuild() {
  if (!g_list) return;
  lv_obj_clean(g_list);
  memset(g_cards, 0, sizeof g_cards);
  lv_obj_scroll_to_y(g_list, 0, LV_ANIM_OFF);
  const PrinterList& l = printers();
  if (l.count == 0) {
    lv_obj_t* box = lv_obj_create(g_list);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, theme::kContentWidth - 2 * theme::kGap, kCardH);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(box, 6, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    text(box, &db_icons_28, theme::secondary(), ICON_PRINTER);
    text(box, &db_font_headline, theme::label(), "No printers yet");
    lv_obj_t* hint = text(box, &db_font_caption, theme::secondary(), "Add up to six in DeskYolk on your PC.");
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    return;
  }
  for (int i = 0; i < l.count; ++i) {
    Card& c = g_cards[i];
    c = make_card(g_list, l.slots[i].name);
    switch (l.slots[i].kind) {
      case PrinterKind::Klipper: build_klipper(c, i); break;
      case PrinterKind::Bambu: build_bambu(c); break;
      default: build_unsupported(c); break;
    }
    render(i);
  }
  // A scrollbar only when there is more than one row.
  lv_obj_set_scrollbar_mode(g_list, l.count > 2 ? LV_SCROLLBAR_MODE_ON : LV_SCROLLBAR_MODE_OFF);
}

// The shell deletes the page when it is left or a printer is opened; everything below
// is built again on return.
void on_deleted(lv_event_t*) {
  g_scroll = lv_obj_get_scroll_y(g_list);
  g_root = g_list = nullptr;
  memset(g_cards, 0, sizeof g_cards);
}

void create(void* parent) {
  g_root = static_cast<lv_obj_t*>(parent);
  lv_obj_add_event_cb(g_root, on_deleted, LV_EVENT_DELETE, nullptr);
  // Rows of two cards; vertical so sideways swipes still change page.
  g_list = lv_obj_create(g_root);
  lv_obj_remove_style_all(g_list);
  lv_obj_set_size(g_list, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_pad_all(g_list, theme::kGap, 0);
  lv_obj_set_style_pad_gap(g_list, theme::kGap, 0);
  lv_obj_set_flex_flow(g_list, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_scroll_dir(g_list, LV_DIR_VER);
  lv_obj_set_scroll_snap_y(g_list, LV_SCROLL_SNAP_START);
  lv_obj_add_flag(g_list, LV_OBJ_FLAG_SCROLL_ONE);
  // remove_style_all dropped the theme's scrollbar: a thin bar in the right gap.
  lv_obj_set_style_width(g_list, 3, LV_PART_SCROLLBAR);
  lv_obj_set_style_radius(g_list, 2, LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_color(g_list, theme::secondary(), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(g_list, LV_OPA_60, LV_PART_SCROLLBAR);
  lv_obj_set_style_pad_right(g_list, 2, LV_PART_SCROLLBAR);
  lv_obj_set_style_pad_ver(g_list, theme::kGap, LV_PART_SCROLLBAR);
  rebuild();
  lv_obj_update_layout(g_list);
  lv_obj_scroll_to_y(g_list, g_scroll, LV_ANIM_OFF);
}

void render_klipper(Card& c, const KlipperState& s) {
  const PrinterState& p = s.printer;

  char buf[64], a[16];
  if (!s.configured) {
    set_text(c.status, "Not set up");
    lv_obj_set_style_bg_color(c.dot, theme::secondary(), 0);
    lv_label_set_long_mode(c.detail, LV_LABEL_LONG_WRAP);
    set_text(c.detail, "Add its address in DeskYolk on your PC.");
    show(c.live, false);
    show(c.footer, false);
    return;
  }
  lv_label_set_long_mode(c.detail, LV_LABEL_LONG_DOT);
  show(c.live, true);
  show(c.footer, true);
  set_text(c.status, phase_name(p.phase));
  lv_obj_set_style_bg_color(c.dot, phase_color(p.phase), 0);

  const bool offline = p.phase == PrintPhase::Offline;
  const bool running = p.phase == PrintPhase::Printing || p.phase == PrintPhase::Paused;
  const bool has_job = running || p.phase == PrintPhase::Complete || p.phase == PrintPhase::Cancelled;
  if (offline) set_text(c.detail, "Off or out of reach");
  else set_text(c.detail, has_job && p.filename[0] ? p.filename : "No print");
  // Last values stay visible but dimmed, so nothing stale looks live.
  lv_obj_set_style_opa(c.live, offline ? LV_OPA_40 : LV_OPA_COVER, 0);

  const int pct = has_job ? static_cast<int>(p.progress * 100.0f) : 0;
  ring_gauge_set(c.ring, pct, phase_color(p.phase));
  snprintf(buf, sizeof buf, "%d%%", pct);
  set_text(c.pct, buf);
  if (running) {
    format_duration(p.eta_s, a, sizeof a, false);
    set_text(c.left, a);
    if (p.layer_total > 0) snprintf(buf, sizeof buf, "L %d/%d", p.layer, p.layer_total);
    else snprintf(buf, sizeof buf, "left");
    set_text(c.layer, buf);
  } else {
    set_text(c.left, "");
    set_text(c.layer, "");
  }
  format_temp(p.nozzle, a, sizeof a);
  snprintf(buf, sizeof buf, "Nozzle %s", a);
  set_text(c.nozzle, buf);
  format_temp(p.bed, a, sizeof a);
  snprintf(buf, sizeof buf, "Bed %s", a);
  set_text(c.bed, buf);
}


void render_bambu(Card& c, const BambuState& b) {

  if (b.phase == BambuPhase::NotSetUp || b.token_expired) {
    set_text(c.status, b.token_expired ? "Signed out" : "Not set up");
    lv_obj_set_style_bg_color(c.dot, b.token_expired ? theme::warning() : theme::secondary(), 0);
    lv_label_set_long_mode(c.detail, LV_LABEL_LONG_WRAP);
    set_text(c.detail, b.token_expired ? "Sign in again in DeskYolk on your PC." : "Sign in from DeskYolk on your PC.");
    show(c.live, false);
    show(c.swatch, false);
    set_text(c.note, kBambuNote);
    lv_obj_set_style_text_color(c.note, theme::secondary(), 0);
    return;
  }
  show(c.live, true);
  lv_label_set_long_mode(c.detail, LV_LABEL_LONG_DOT);
  set_text(c.status, bambu_name(b.phase));
  lv_obj_set_style_bg_color(c.dot, bambu_color(b.phase), 0);

  const bool offline = b.phase == BambuPhase::Offline;
  const bool running = b.phase == BambuPhase::Printing || b.phase == BambuPhase::Paused ||
                       b.phase == BambuPhase::Preparing;
  const bool has_job = running || b.phase == BambuPhase::Finished || b.phase == BambuPhase::Failed;
  if (offline) set_text(c.detail, "Off or out of reach");
  else set_text(c.detail, has_job && b.filename[0] ? b.filename : "No print");
  lv_obj_set_style_opa(c.live, offline ? LV_OPA_40 : LV_OPA_COVER, 0);

  char buf[64], a[16];
  const int pct = has_job ? b.percent : 0;
  ring_gauge_set(c.ring, pct, bambu_color(b.phase));
  snprintf(buf, sizeof buf, "%d%%", pct);
  set_text(c.pct, buf);
  if (running && b.phase != BambuPhase::Preparing) {
    format_duration(b.remaining_min * 60, a, sizeof a, false);
    set_text(c.left, a);
    if (b.layer_total > 0) snprintf(buf, sizeof buf, "L %d/%d", b.layer, b.layer_total);
    else snprintf(buf, sizeof buf, "left");
    set_text(c.layer, buf);
  } else {
    set_text(c.left, "");
    set_text(c.layer, "");
  }
  format_temp(b.nozzle, a, sizeof a);
  snprintf(buf, sizeof buf, "Nozzle %s", a);
  set_text(c.nozzle, buf);
  format_temp(b.bed, a, sizeof a);
  snprintf(buf, sizeof buf, "Bed %s", a);
  set_text(c.bed, buf);

  show(c.swatch, b.ams_color != 0 && !offline);
  if (b.ams_color) lv_obj_set_style_bg_color(c.swatch, lv_color_hex(b.ams_color & 0xFFFFFF), 0);
  const bool err = b.error[0] && !offline;
  set_text(c.note, err ? b.error : kBambuNote);
  lv_obj_set_style_text_color(c.note, err ? theme::destructive() : theme::secondary(), 0);
}
void render(int slot) {
  if (slot < 0 || slot >= kMaxPrinters) return;
  Card& c = g_cards[slot];
  if (!c.root) return;
  const PrinterList& l = printers();
  if (slot >= l.count) return;
  switch (l.slots[slot].kind) {
    case PrinterKind::Klipper: render_klipper(c, moonraker_state(slot)); break;
    case PrinterKind::Bambu: render_bambu(c, bambu_state(slot)); break;
    default: break;
  }
}

// The pill follows the first printing printer, then paused, then failed.
void update_pill() {
  const PrinterList& l = printers();
  PrinterActivity act[kMaxPrinters];
  for (int i = 0; i < l.count; ++i) act[i] = printer_activity(i);
  const int slot = printers_pill_slot(act, l.count);
  if (slot < 0) {
    shell_set_print_pill(false, 0, theme::ok());
    return;
  }
  int pct = 0;
  if (l.slots[slot].kind == PrinterKind::Klipper) pct = static_cast<int>(moonraker_state(slot).printer.progress * 100.0f);
  else pct = bambu_state(slot).percent;
  const lv_color_t color = act[slot] == PrinterActivity::Printing ? theme::ok()
                           : act[slot] == PrinterActivity::Paused ? theme::warning()
                                                                  : theme::destructive();
  shell_set_print_pill(true, pct, color);
}

void on_printer(Topic, const void* payload, void*) {
  const uint8_t slot = static_cast<const PrinterEvent*>(payload)->slot;
  update_pill();
  if (slot == kAllPrinters) g_scroll = 0, rebuild();
  else render(slot);
}
}  // namespace

void page_printers_register() {
  registry_add(PageInfo{"printers", "Printers", 0xE141 /* printer */, 30, create, nullptr, nullptr});
  bus_subscribe(Topic::Printer, on_printer, nullptr);
  klipper_view_init();
}
