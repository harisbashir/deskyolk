#include "ui/widgets/confirm_sheet.h"

#include "ui/theme.h"

namespace {
struct Pending {
  void (*fn)(void*);
  void* ctx;
};
Pending g_pending;
lv_obj_t* g_backdrop = nullptr;

void close_sheet() {
  if (g_backdrop) lv_obj_delete_async(g_backdrop);
  g_backdrop = nullptr;
}

void on_cancel(lv_event_t*) { close_sheet(); }

void on_confirm(lv_event_t*) {
  const Pending p = g_pending;
  close_sheet();
  if (p.fn) p.fn(p.ctx);
}

lv_obj_t* sheet_button(lv_obj_t* parent, const char* text, lv_color_t bg, lv_event_cb_t cb) {
  lv_obj_t* b = lv_button_create(parent);
  lv_obj_remove_style_all(b);
  lv_obj_add_style(b, theme::button_style(), 0);
  lv_obj_set_style_bg_color(b, bg, 0);
  lv_obj_add_style(b, theme::button_pressed_style(), LV_STATE_PRESSED);
  lv_obj_set_flex_grow(b, 1);
  lv_obj_set_height(b, 44);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* l = lv_label_create(b);
  lv_obj_set_style_text_font(l, &db_font_headline, 0);  // semibold: white on accent/red ≥ 3:1
  lv_label_set_text(l, text);
  lv_obj_center(l);
  return b;
}
}  // namespace

void confirm_sheet_show(const char* title, const char* body, const char* confirm_label, bool destructive,
                        void (*on_confirm_fn)(void*), void* ctx, const char* cancel_label) {
  close_sheet();
  g_pending = Pending{on_confirm_fn, ctx};

  g_backdrop = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(g_backdrop);
  lv_obj_set_size(g_backdrop, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_bg_color(g_backdrop, theme::bg(), 0);
  lv_obj_set_style_bg_opa(g_backdrop, LV_OPA_70, 0);
  lv_obj_add_flag(g_backdrop, LV_OBJ_FLAG_CLICKABLE);  // swallow taps behind the sheet

  lv_obj_t* card = lv_obj_create(g_backdrop);
  lv_obj_remove_style_all(card);
  lv_obj_add_style(card, theme::card_style(), 0);
  lv_obj_set_width(card, 280);
  lv_obj_set_height(card, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(card, 16, 0);
  lv_obj_set_style_pad_row(card, 8, 0);
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
  lv_obj_center(card);

  lv_obj_t* t = lv_label_create(card);
  lv_obj_set_style_text_font(t, &db_font_headline, 0);
  lv_label_set_text(t, title);

  if (body && body[0]) {
    lv_obj_t* b = lv_label_create(card);
    lv_obj_set_width(b, LV_PCT(100));
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(b, theme::secondary(), 0);
    lv_label_set_text(b, body);
  }

  lv_obj_t* row = lv_obj_create(card);
  lv_obj_remove_style_all(row);
  lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(row, theme::kGap, 0);
  lv_obj_set_style_pad_top(row, 8, 0);
  sheet_button(row, cancel_label ? cancel_label : "Cancel", theme::control(), on_cancel);
  sheet_button(row, confirm_label, destructive ? theme::destructive() : theme::accent(), on_confirm);
}

void confirm_sheet_dismiss() {
  g_pending = Pending{nullptr, nullptr};
  close_sheet();
}
