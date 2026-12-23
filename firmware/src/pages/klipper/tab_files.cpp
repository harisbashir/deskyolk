// Files tab: G-code files on the printer, newest first. Tap → "Print <name>?"
// sheet → printer.print.start. Blocked while printing or paused.
#include <cstdio>
#include <cstring>
#include <strings.h>

#include <ArduinoJson.h>

#include "pages/klipper/klipper_view.h"
#include "ui/theme.h"
#include "ui/widgets/confirm_sheet.h"

namespace {
constexpr int kShown = 20;  // rows cost LVGL heap; older files stay in Mainsail

lv_obj_t* g_list = nullptr;
lv_obj_t* g_reason = nullptr;
lv_obj_t* g_refresh = nullptr;
char g_paths[kShown][sizeof(FileEntry::path)];
int g_count = 0;
int g_pending = -1;  // file the sheet is asking about

// "folder/my_benchy.gcode" → "my benchy". Underscores become spaces so long
// slicer names can wrap onto a second line.
void display_name(const char* path, char* out, size_t len) {
  const char* slash = strrchr(path, '/');
  strlcpy(out, slash ? slash + 1 : path, len);
  if (char* dot = strrchr(out, '.')) {
    if (strcasecmp(dot, ".gcode") == 0 || strcasecmp(dot, ".gco") == 0 || strcasecmp(dot, ".g") == 0) *dot = '\0';
  }
  for (char* c = out; *c; ++c) if (*c == '_') *c = ' ';
}

void on_start_confirmed(void*) {
  const int i = g_pending;
  g_pending = -1;
  if (i < 0 || i >= g_count) return;
  const PrinterState& p = sv_state().printer;
  if (!sv_allowed(canStartPrint(p))) return;  // state may have changed while the sheet was up
  JsonDocument d;
  d["filename"] = g_paths[i];
  String params;
  serializeJson(d, params);
  if (!sv_call("printer.print.start", params.c_str())) sv_allowed({false, "Printer isn't connected"});
}

void on_file(lv_event_t* e) {
  const int i = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  if (i < 0 || i >= g_count) return;
  if (!sv_allowed(canJog(sv_state().printer))) return;  // offline / printing / paused
  char name[40], title[56];
  display_name(g_paths[i], name, sizeof name);
  snprintf(title, sizeof title, "Print %s?", name);
  g_pending = i;
  confirm_sheet_show(title, "Check that the bed is clear first.", "Start Print", false, on_start_confirmed, nullptr);
}

lv_obj_t* file_row(int i) {
  lv_obj_t* r = lv_obj_create(g_list);
  lv_obj_remove_style_all(r);
  lv_obj_add_style(r, theme::card_style(), 0);
  lv_obj_set_style_bg_color(r, theme::control(), LV_STATE_PRESSED);
  // Slicer names share a long printer prefix, so give the name two lines.
  lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_min_height(r, 44, 0);
  lv_obj_set_style_pad_hor(r, 10, 0);
  lv_obj_set_style_pad_ver(r, 6, 0);
  lv_obj_set_style_pad_column(r, 8, 0);
  lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_add_event_cb(r, on_file, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
  char name[64];
  display_name(g_paths[i], name, sizeof name);
  lv_obj_t* l = sv_label(r, &db_font_body, theme::label(), name);
  lv_obj_set_width(l, 1);  // a fixed width lets the label wrap; flex-grow sizes it
  lv_obj_set_flex_grow(l, 1);
  lv_obj_set_style_max_height(l, 2 * lv_font_get_line_height(&db_font_body), 0);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  sv_label(r, &db_icons_20, theme::secondary(), ICON_FORWARD);
  return r;
}

void on_files(const FileEntry* files, size_t n) {
  if (!g_list) return;  // tab closed while loading
  g_count = 0;
  for (size_t i = 0; i < n && g_count < kShown; ++i) strlcpy(g_paths[g_count++], files[i].path, sizeof g_paths[0]);
  lv_obj_clean(g_list);
  if (g_count == 0) {
    sv_label(g_list, &db_font_body, theme::secondary(), "No files on the printer.");
    return;
  }
  for (int i = 0; i < g_count; ++i) file_row(i);
}

void request() {
  if (!g_list) return;
  lv_obj_clean(g_list);
  sv_label(g_list, &db_font_caption, theme::secondary(), "Loading files…");
  sv_list_files(on_files);
}

void on_refresh(lv_event_t*) { request(); }

void create(lv_obj_t* body) {
  lv_obj_t* head = sv_row(body);
  g_reason = sv_label(head, &db_font_caption, theme::secondary(), "Newest first");
  lv_obj_set_flex_grow(g_reason, 1);
  g_refresh = sv_button(head, ICON_REFRESH, "Refresh", theme::control(), on_refresh);

  g_list = lv_obj_create(body);
  lv_obj_remove_style_all(g_list);
  lv_obj_set_size(g_list, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(g_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(g_list, 6, 0);
  lv_obj_remove_flag(g_list, LV_OBJ_FLAG_SCROLLABLE);
  request();
}

void update(const KlipperState& s) {
  if (!g_list) return;
  const Verdict v = canJog(s.printer);
  sv_text(g_reason, v.ok ? "Newest first" : v.reason);
  lv_obj_set_style_text_color(g_reason, v.ok ? theme::secondary() : theme::warning(), 0);
  lv_obj_set_style_opa(g_list, v.ok ? LV_OPA_COVER : LV_OPA_40, 0);
}

void destroy() { g_list = g_reason = g_refresh = nullptr; }
}  // namespace

const KlipperTab kTabFiles{"Files", create, update, destroy};
