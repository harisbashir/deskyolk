// Macros tab: every gcode_macro a person would run, two per row. Klipper's
// internal ones (leading "_", PAUSE, PRINT_START, …) are hidden.
#include <cstdio>
#include <cstring>

#include "format.h"
#include "pages/klipper/klipper_view.h"
#include "ui/theme.h"
#include "ui/widgets/banner.h"

namespace {
constexpr int kNameLen = 32;

lv_obj_t* g_grid = nullptr;
lv_obj_t* g_status = nullptr;
char g_names[kMaxMacros][kNameLen];
int g_count = 0;
uint32_t g_asked = 0;
bool g_loading = false;

void on_macro(lv_event_t* e) {
  const int i = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  if (i < 0 || i >= g_count) return;
  if (!sv_allowed(canCommand(sv_state().printer))) return;
  sv_gcode(g_names[i]);
  char label[40], msg[64];
  macro_label(g_names[i], "", label, sizeof label);
  snprintf(msg, sizeof msg, "Running %s…", label);
  banner_show(msg, theme::control(), 2000);
}

void on_macros(const char* const* names, size_t n) {
  if (!g_grid) return;  // tab closed while loading
  g_loading = false;
  g_count = 0;
  for (size_t i = 0; i < n && g_count < static_cast<int>(kMaxMacros); ++i) {
    if (!isInternalMacro(names[i])) strlcpy(g_names[g_count++], names[i], kNameLen);
  }
  lv_obj_clean(g_grid);
  g_status = nullptr;
  if (g_count == 0) {
    g_status = sv_label(g_grid, &db_font_body, theme::secondary(), "No macros to show.");
    return;
  }
  lv_obj_update_layout(g_grid);
  for (int i = 0; i < g_count; ++i) {
    char label[40];
    macro_label(g_names[i], "", label, sizeof label);
    lv_obj_t* b = sv_button(g_grid, nullptr, label, theme::control(), on_macro,
                            reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    // Two per row; long names wrap to two lines and end in "…" past that.
    lv_obj_set_size(b, (lv_obj_get_content_width(g_grid) - theme::kGap) / 2, 52);
    lv_obj_set_style_pad_hor(b, 6, 0);
    lv_obj_t* l = lv_obj_get_child(b, 0);
    lv_obj_set_style_text_font(l, &db_font_body, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_max_height(l, 2 * lv_font_get_line_height(&db_font_body), 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  }
}

void request() {
  g_asked = lv_tick_get();
  g_loading = true;
  sv_list_macros(on_macros);
}

void create(lv_obj_t* body) {
  g_grid = lv_obj_create(body);
  lv_obj_remove_style_all(g_grid);
  lv_obj_set_size(g_grid, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(g_grid, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_column(g_grid, theme::kGap, 0);
  lv_obj_set_style_pad_row(g_grid, theme::kGap, 0);
  lv_obj_remove_flag(g_grid, LV_OBJ_FLAG_SCROLLABLE);
  g_status = sv_label(g_grid, &db_font_caption, theme::secondary(), "Loading macros…");
  request();
}

void update(const KlipperState& s) {
  // Still loading after 10 s (offline at open, or the reply was lost): ask again once ready.
  if (g_grid && g_loading && canCommand(s.printer).ok && lv_tick_elaps(g_asked) > 10000) request();
}

void destroy() { g_grid = g_status = nullptr; }
}  // namespace

const KlipperTab kTabMacros{"Macros", create, update, destroy};
