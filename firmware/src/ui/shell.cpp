#include "ui/shell.h"

#include <cstring>

#include "board_pins.h"
#include "page_registry.h"
#include "ui/theme.h"
#include "ui/widgets/ring_gauge.h"

namespace {
constexpr int kMaxPushed = 4;
constexpr int kPillArea = 40;
constexpr int kMaxItemH = 56;

lv_obj_t* g_rail = nullptr;
lv_obj_t* g_items = nullptr;
lv_obj_t* g_pill = nullptr;
lv_obj_t* g_pill_ring = nullptr;
lv_obj_t* g_pill_label = nullptr;
lv_obj_t* g_content = nullptr;
lv_obj_t* g_page = nullptr;  // the current page; null while a pushed view covers it
lv_obj_t* g_buttons[kRegistryMaxPages] = {};
lv_obj_t* g_stack[kMaxPushed] = {};
int g_stack_size = 0;
int g_current = -1;
void (*g_rail_hold)() = nullptr;
uint32_t g_hold_start = 0;
bool g_hold_armed = false;
constexpr uint32_t kRailHoldMs = 3000;
constexpr int kRailHoldTopPx = 60;

void encode_utf8(uint32_t cp, char out[5]) {
  if (cp < 0x80) {
    out[0] = static_cast<char>(cp);
    out[1] = 0;
  } else if (cp < 0x800) {
    out[0] = static_cast<char>(0xC0 | (cp >> 6));
    out[1] = static_cast<char>(0x80 | (cp & 0x3F));
    out[2] = 0;
  } else {
    out[0] = static_cast<char>(0xE0 | (cp >> 12));
    out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out[2] = static_cast<char>(0x80 | (cp & 0x3F));
    out[3] = 0;
  }
}

void style_item(int i, bool selected) {
  lv_obj_t* btn = g_buttons[i];
  lv_obj_t* icon = lv_obj_get_child(btn, 0);
  lv_obj_set_style_bg_opa(icon, selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
  lv_obj_set_style_text_color(icon, selected ? theme::label() : theme::secondary(), 0);
}

// Only what is on screen exists: a page is deleted when it is left or covered by a
// pushed view, and built again from its cached data on return. LVGL's pool can't
// hold every page plus the printer view, and LVGL hangs when the pool runs out.
void drop_page() {
  if (!g_page) return;
  const PageInfo& page = registry_at(g_current);
  if (page.on_hide) page.on_hide();
  lv_obj_t* box = g_page;
  g_page = nullptr;
  lv_obj_delete(box);  // the page's LV_EVENT_DELETE handler forgets its widgets
}

void build_page() {
  if (g_page || g_current < 0) return;
  const PageInfo& page = registry_at(g_current);
  g_page = lv_obj_create(g_content);
  lv_obj_remove_style_all(g_page);
  lv_obj_set_size(g_page, LV_PCT(100), LV_PCT(100));
  lv_obj_remove_flag(g_page, LV_OBJ_FLAG_SCROLLABLE);
  if (page.create) page.create(g_page);
  if (page.on_show) page.on_show();
}

void show_index(int index) {
  if (index < 0 || index >= static_cast<int>(registry_count())) return;
  while (g_stack_size > 0) lv_obj_delete(g_stack[--g_stack_size]);
  if (index != g_current) {
    drop_page();
    if (g_current >= 0) style_item(g_current, false);
    style_item(index, true);
    g_current = index;
  }
  build_page();
}

void on_item_clicked(lv_event_t* e) {
  show_index(static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))));
}

void on_gesture(lv_event_t*) {
  if (g_stack_size > 0) return;  // pushed views own their gestures
  const lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
  const int n = static_cast<int>(registry_count());
  if (dir == LV_DIR_LEFT && g_current + 1 < n) show_index(g_current + 1);
  if (dir == LV_DIR_RIGHT && g_current > 0) show_index(g_current - 1);
}

// Rail press handling: a 3 s hold in the top 60 px fires g_rail_hold and suppresses the click.
void on_rail_press(lv_event_t* e) {
  lv_point_t p;
  lv_indev_get_point(lv_indev_active(), &p);
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) {
    g_hold_armed = p.y < kRailHoldTopPx;
    g_hold_start = lv_tick_get();
    return;
  }
  if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
    g_hold_armed = false;
    return;
  }
  if (!g_hold_armed || p.y >= kRailHoldTopPx || p.x >= theme::kRailWidth) {
    g_hold_armed = false;
    return;
  }
  if (lv_tick_elaps(g_hold_start) >= kRailHoldMs) {
    g_hold_armed = false;
    lv_indev_wait_release(lv_indev_active());
    if (g_rail_hold) g_rail_hold();
  }
}

void on_pill_clicked(lv_event_t*) { shell_show_page("printers"); }

lv_obj_t* make_item(lv_obj_t* parent, const PageInfo& page, int index, int height) {
  lv_obj_t* btn = lv_obj_create(parent);
  lv_obj_remove_style_all(btn);
  lv_obj_set_size(btn, theme::kRailWidth, height);
  lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(btn, on_item_clicked, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(index)));
  lv_obj_add_event_cb(btn, on_rail_press, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(btn, on_rail_press, LV_EVENT_PRESSING, nullptr);
  lv_obj_add_event_cb(btn, on_rail_press, LV_EVENT_RELEASED, nullptr);
  lv_obj_add_event_cb(btn, on_rail_press, LV_EVENT_PRESS_LOST, nullptr);

  char glyph[5];
  encode_utf8(page.icon, glyph);
  lv_obj_t* icon = lv_label_create(btn);
  lv_label_set_text(icon, glyph);
  lv_obj_set_style_text_font(icon, &db_icons_20, 0);
  lv_obj_set_style_bg_color(icon, theme::accent(), 0);
  lv_obj_set_style_radius(icon, 8, 0);
  lv_obj_set_style_pad_hor(icon, 7, 0);
  lv_obj_set_style_pad_ver(icon, 4, 0);
  lv_obj_center(icon);
  return btn;
}

// Icon-only items share the height the pill leaves, so every page fits without scrolling.
void layout_items() {
  const bool pill = !lv_obj_has_flag(g_pill, LV_OBJ_FLAG_HIDDEN);
  const int avail = DB_SCREEN_H - (pill ? kPillArea : 0);
  const int n = static_cast<int>(registry_count());
  lv_obj_set_height(g_items, avail);
  if (n == 0) return;
  int h = avail / n;
  if (h > kMaxItemH) h = kMaxItemH;
  for (int i = 0; i < n && i < static_cast<int>(kRegistryMaxPages); ++i) lv_obj_set_height(g_buttons[i], h);
}
}  // namespace

void shell_create() {
  lv_obj_t* scr = lv_screen_active();
  lv_obj_clean(scr);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(scr, theme::bg(), 0);

  g_rail = lv_obj_create(scr);
  lv_obj_remove_style_all(g_rail);
  lv_obj_set_size(g_rail, theme::kRailWidth, DB_SCREEN_H);
  lv_obj_set_pos(g_rail, 0, 0);
  lv_obj_remove_flag(g_rail, LV_OBJ_FLAG_SCROLLABLE);

  const size_t n = registry_count();
  const int item_h = 40;  // layout_items() sets the real height
  g_items = lv_obj_create(g_rail);
  lv_obj_remove_style_all(g_items);
  lv_obj_set_size(g_items, theme::kRailWidth, DB_SCREEN_H);
  lv_obj_set_flex_flow(g_items, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(g_items, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(g_items, LV_SCROLLBAR_MODE_OFF);
  for (size_t i = 0; i < n && i < kRegistryMaxPages; ++i) {
    g_buttons[i] = make_item(g_items, registry_at(i), static_cast<int>(i), item_h);
    style_item(static_cast<int>(i), false);
  }

  g_pill = lv_obj_create(g_rail);
  lv_obj_remove_style_all(g_pill);
  lv_obj_set_size(g_pill, theme::kRailWidth, kPillArea);
  lv_obj_align(g_pill, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_add_flag(g_pill, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(g_pill, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(g_pill, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(g_pill, on_pill_clicked, LV_EVENT_CLICKED, nullptr);
  g_pill_ring = ring_gauge_create(g_pill, 36);
  lv_obj_center(g_pill_ring);
  g_pill_label = lv_label_create(g_pill);
  lv_obj_set_style_text_font(g_pill_label, &db_font_caption, 0);
  lv_obj_set_style_text_letter_space(g_pill_label, -1, 0);  // "100%" inside a 36 px ring
  lv_obj_set_style_text_color(g_pill_label, theme::label(), 0);
  lv_obj_center(g_pill_label);

  g_content = lv_obj_create(scr);
  lv_obj_remove_style_all(g_content);
  lv_obj_set_size(g_content, theme::kContentWidth, DB_SCREEN_H);
  lv_obj_set_pos(g_content, theme::kRailWidth, 0);
  lv_obj_remove_flag(g_content, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(g_content, on_gesture, LV_EVENT_GESTURE, nullptr);

  layout_items();
  g_current = -1;
  g_stack_size = 0;
  if (n > 0) show_index(0);
}

void shell_show_page(const char* id) {
  for (size_t i = 0; i < registry_count(); ++i) {
    if (strcmp(registry_at(i).id, id) == 0) {
      show_index(static_cast<int>(i));
      return;
    }
  }
}

lv_obj_t* shell_content() { return g_content; }

void shell_push(lv_obj_t* view) {
  if (g_stack_size >= kMaxPushed) {
    lv_obj_delete(view);
    return;
  }
  lv_obj_set_parent(view, g_content);
  lv_obj_set_size(view, LV_PCT(100), LV_PCT(100));
  lv_obj_set_pos(view, 0, 0);
  if (g_stack_size > 0) lv_obj_add_flag(g_stack[g_stack_size - 1], LV_OBJ_FLAG_HIDDEN);
  else drop_page();
  g_stack[g_stack_size++] = view;
}

void shell_pop() {
  if (g_stack_size == 0) return;
  lv_obj_delete(g_stack[--g_stack_size]);
  if (g_stack_size > 0) lv_obj_remove_flag(g_stack[g_stack_size - 1], LV_OBJ_FLAG_HIDDEN);
  else build_page();
}

void shell_set_print_pill(bool visible, int percent, lv_color_t color) {
  if (g_pill == nullptr) return;
  if (visible) {
    lv_obj_remove_flag(g_pill, LV_OBJ_FLAG_HIDDEN);
    ring_gauge_set(g_pill_ring, percent, color);
    lv_label_set_text_fmt(g_pill_label, "%d%%", percent < 0 ? 0 : (percent > 100 ? 100 : percent));
  } else {
    lv_obj_add_flag(g_pill, LV_OBJ_FLAG_HIDDEN);
  }
  layout_items();
}

void shell_set_rail_hold(void (*fn)()) { g_rail_hold = fn; }
