// Music page: album art, title/artist/app, progress, transport, system volume
// with a mute toggle, and a button that opens the PC's music app.
#include <Arduino.h>
#include <lvgl.h>

#include <cstdio>
#include <cstring>

#include "bus.h"
#include "format.h"
#include "page_registry.h"
#include "pages/pages.h"
#include "pages/pc_presence.h"
#include "protocol.h"
#include "services/companion_link.h"
#include "services/pc_ctl.h"
#include "ui/rgb565.h"
#include "ui/theme.h"
#include "ui/widgets/banner.h"
#include "ui/widgets/state_view.h"

namespace {

constexpr int kArt = 96;
constexpr int kMid = theme::kContentWidth / 2;
constexpr uint32_t kVolumeDebounceMs = 150;
constexpr uint32_t kVolumeHoldMs = 1500;  // ignore echoed volume this long after a local change

Media g_media{};
bool g_have_media = false;
uint32_t g_media_ms = 0;  // when position_s was reported
uint32_t g_art_ready_id = 0;
Rgb565Image g_art;

int32_t g_vol_pending = -1;
uint32_t g_vol_changed_ms = 0;

lv_obj_t* g_root = nullptr;
lv_obj_t* g_art_box = nullptr;
lv_obj_t* g_art_img = nullptr;
lv_obj_t* g_art_glyph = nullptr;
lv_obj_t* g_title = nullptr;
lv_obj_t* g_artist = nullptr;
lv_obj_t* g_app = nullptr;
lv_obj_t* g_bar = nullptr;
lv_obj_t* g_pos = nullptr;
lv_obj_t* g_dur = nullptr;
lv_obj_t* g_play_icon = nullptr;
lv_obj_t* g_volume = nullptr;
lv_obj_t* g_mute_btn = nullptr;
lv_obj_t* g_mute_icon = nullptr;
lv_obj_t* g_vol_hi = nullptr;
lv_obj_t* g_open_pill = nullptr;  // "Open music app", over the "Nothing playing" message
lv_obj_t* g_open_btn = nullptr;   // the same while something plays, beside the transport
lv_obj_t* g_state = nullptr;
char g_state_text[80] = "";
int g_state_kind = -1;
lv_timer_t* g_tick = nullptr;

lv_obj_t* label(lv_obj_t* parent, const lv_font_t* font, lv_color_t color) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, color, 0);
  lv_label_set_text(l, "");
  return l;
}

lv_obj_t* icon_button(int size, const char* glyph, lv_event_cb_t cb, bool filled, lv_obj_t** icon_out,
                      const lv_font_t* font = &db_icons_28) {
  lv_obj_t* b = lv_obj_create(g_root);
  lv_obj_remove_style_all(b);
  lv_obj_set_size(b, size, size);
  lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(b, filled ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
  lv_obj_set_style_bg_color(b, theme::label(), 0);
  // Press state: filled button dims, bare button gets a control-coloured disc.
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(b, filled ? theme::secondary() : theme::control(), LV_STATE_PRESSED);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* i = label(b, font, filled ? theme::bg() : theme::label());
  lv_label_set_text(i, glyph);
  lv_obj_center(i);
  if (icon_out) *icon_out = i;
  return b;
}

int32_t position_now(uint32_t now) {
  if (g_media.position_s < 0) return -1;
  int32_t p = g_media.position_s;
  if (g_media.playing) p += static_cast<int32_t>((now - g_media_ms) / 1000);
  if (g_media.duration_s > 0 && p > g_media.duration_s) p = g_media.duration_s;
  return p;
}

void render_progress() {
  if (!g_root) return;
  const bool known = g_media.duration_s > 0 && g_media.position_s >= 0;
  if (!known) {
    lv_obj_add_flag(g_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_pos, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_dur, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_obj_remove_flag(g_bar, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(g_pos, LV_OBJ_FLAG_HIDDEN);
  lv_obj_remove_flag(g_dur, LV_OBJ_FLAG_HIDDEN);
  const int32_t p = position_now(millis());
  lv_bar_set_value(g_bar, static_cast<int32_t>((int64_t)p * 1000 / g_media.duration_s), LV_ANIM_OFF);
  char b[16];
  format_duration(p, b, sizeof b, true);
  lv_label_set_text(g_pos, b);
  format_duration(g_media.duration_s, b, sizeof b, true);
  lv_label_set_text(g_dur, b);
}

void render_art() {
  if (!g_root) return;
  const bool show = g_media.art_id != 0 && g_media.art_id == g_art_ready_id && g_art.loaded;
  if (show) {
    lv_image_set_src(g_art_img, &g_art.dsc);
    lv_obj_invalidate(g_art_img);
    lv_obj_remove_flag(g_art_img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_art_glyph, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(g_art_img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(g_art_glyph, LV_OBJ_FLAG_HIDDEN);
  }
}

void render_media() {
  if (!g_root || !g_have_media) return;
  lv_label_set_text(g_title, g_media.title);
  lv_label_set_text(g_artist, g_media.artist);
  lv_label_set_text(g_app, g_media.app);
  lv_label_set_text(g_play_icon, g_media.playing ? ICON_PAUSE : ICON_PLAY);
  const bool holding = lv_obj_has_state(g_volume, LV_STATE_PRESSED) || g_vol_pending >= 0 ||
                       millis() - g_vol_changed_ms < kVolumeHoldMs;
  if (!holding) lv_slider_set_value(g_volume, g_media.volume, LV_ANIM_OFF);
  render_progress();
  render_art();
}

void render_state() {
  if (!g_root) return;
  const uint32_t now = millis();
  const PcStatus s = pc_presence_status(now);
  char text[80];
  ViewState vs = ViewState::Live;
  if (s == PcStatus::Waiting) {
    pc_presence_waiting_text(now, text, sizeof text);
    vs = g_have_media && g_media.title[0] ? ViewState::Unavailable : ViewState::Connecting;
  } else if (s == PcStatus::Connecting) {
    snprintf(text, sizeof text, "Connecting to your PC\xE2\x80\xA6");
    vs = ViewState::Connecting;
  } else if (!g_have_media || g_media.title[0] == '\0') {
    snprintf(text, sizeof text, "Nothing playing");
    vs = ViewState::Connecting;  // opaque: no controls without a session
  } else {
    text[0] = '\0';
  }
  // The open buttons need the PC app; the pill shows only with nothing playing.
  const bool pc_on = s == PcStatus::Live;
  const bool idle = !g_have_media || g_media.title[0] == '\0';
  if (pc_on && idle) lv_obj_remove_flag(g_open_pill, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(g_open_pill, LV_OBJ_FLAG_HIDDEN);
  if (pc_on && !idle) lv_obj_remove_flag(g_open_btn, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(g_open_btn, LV_OBJ_FLAG_HIDDEN);
  if (static_cast<int>(vs) == g_state_kind && strcmp(text, g_state_text) == 0) return;
  g_state_kind = static_cast<int>(vs);
  snprintf(g_state_text, sizeof g_state_text, "%s", text);
  state_view_set(g_state, vs, text);
  // state_view_set raises the overlay. With the PC connected but nothing playing, system
  // volume and mute stay usable above it, along with the open-app pill.
  if (pc_on && idle) {
    lv_obj_move_foreground(g_mute_btn);
    lv_obj_move_foreground(g_volume);
    lv_obj_move_foreground(g_vol_hi);
  }
  lv_obj_move_foreground(g_open_pill);
}

void render_mute() {
  if (!g_root) return;
  const bool muted = pc_ctl_known() && pc_ctl_state().muted;
  lv_label_set_text(g_mute_icon, muted ? ICON_MUTE : ICON_VOLUME_LOW);
  lv_obj_set_style_text_color(g_mute_icon, muted ? theme::destructive() : theme::secondary(), 0);
}

void on_prev(lv_event_t*) { companion_send_cmd("media.prev", -1); }
void on_next(lv_event_t*) { companion_send_cmd("media.next", -1); }
void on_play(lv_event_t*) {
  if (!companion_send_cmd("media.playpause", -1)) return;
  // Optimistic: flip now, the next media message confirms.
  if (g_have_media) {
    g_media.position_s = position_now(millis());
    g_media_ms = millis();
    g_media.playing = !g_media.playing;
  }
  lv_label_set_text(g_play_icon, g_media.playing ? ICON_PAUSE : ICON_PLAY);
}

void on_mute(lv_event_t*) {
  if (!pc_ctl_known()) {
    banner_show(pc_presence_connected() ? "Update DeskYolk on your PC" : "PC not connected", theme::control(), 2500);
    return;
  }
  if (!companion_send_cmd(pc_action_cmd(PcAction::Mute), -1)) banner_show("PC not connected", theme::control(), 2000);
}

void on_open(lv_event_t*) {
  if (companion_send_cmd("media.open", -1)) banner_show("Opening your music app", theme::control(), 2000);
  else banner_show("PC not connected", theme::control(), 2000);
}

void on_volume(lv_event_t*) {
  g_vol_pending = lv_slider_get_value(g_volume);
  g_vol_changed_ms = millis();
}

void send_volume() {
  if (g_vol_pending < 0) return;
  companion_send_cmd("media.volume", g_vol_pending);
  g_vol_pending = -1;
  g_vol_changed_ms = millis();
}

void tick(lv_timer_t*) {
  const uint32_t now = millis();
  if (now - g_vol_changed_ms >= kVolumeDebounceMs) send_volume();
  static uint32_t last_slow = 0;
  if (now - last_slow >= 500) {
    last_slow = now;
    if (g_media.playing) render_progress();
    render_state();
  }
}

void on_media(Topic, const void* p, void*) {
  const Media& m = *static_cast<const Media*>(p);
  g_media = m;
  g_media_ms = millis();
  g_have_media = true;
  render_media();
  render_state();
}

void on_art(Topic, const void* p, void*) {
  g_art_ready_id = static_cast<const ImageReady*>(p)->id;
  g_art.loaded = false;
  rgb565_load(g_art, "/art/current.bin", kArt, kArt);
  render_art();
}

void on_link(Topic, const void*, void*) { render_state(); }
void on_pcctl(Topic, const void*, void*) { render_mute(); }

// The shell deletes the page when it is left; everything below is built again on return.
void on_deleted(lv_event_t*) {
  send_volume();  // a change still waiting out the debounce
  lv_timer_delete(g_tick);
  g_tick = nullptr;
  g_root = nullptr;  // every render checks it before touching the other widgets
}

void create(void* parent) {
  g_root = static_cast<lv_obj_t*>(parent);
  lv_obj_add_event_cb(g_root, on_deleted, LV_EVENT_DELETE, nullptr);

  g_art_box = lv_obj_create(g_root);
  lv_obj_remove_style_all(g_art_box);
  lv_obj_set_size(g_art_box, kArt, kArt);
  lv_obj_set_pos(g_art_box, 12, 12);
  lv_obj_set_style_radius(g_art_box, 8, 0);
  lv_obj_set_style_clip_corner(g_art_box, true, 0);
  lv_obj_set_style_bg_color(g_art_box, theme::card(), 0);
  lv_obj_set_style_bg_opa(g_art_box, LV_OPA_COVER, 0);
  lv_obj_remove_flag(g_art_box, LV_OBJ_FLAG_SCROLLABLE);
  g_art_glyph = label(g_art_box, &db_icons_28, theme::secondary());
  lv_label_set_text(g_art_glyph, ICON_MUSIC);
  lv_obj_center(g_art_glyph);
  g_art_img = lv_image_create(g_art_box);
  lv_obj_set_pos(g_art_img, 0, 0);
  lv_obj_add_flag(g_art_img, LV_OBJ_FLAG_HIDDEN);

  const int tx = 120, tw = theme::kContentWidth - tx - 12;
  g_title = label(g_root, &db_font_headline, theme::label());
  lv_obj_set_width(g_title, tw);
  lv_label_set_long_mode(g_title, LV_LABEL_LONG_DOT);
  lv_obj_set_height(g_title, 2 * lv_font_get_line_height(&db_font_headline));
  lv_obj_set_pos(g_title, tx, 12);
  g_artist = label(g_root, &db_font_body, theme::secondary());
  lv_obj_set_width(g_artist, tw);
  lv_label_set_long_mode(g_artist, LV_LABEL_LONG_DOT);
  lv_obj_set_height(g_artist, lv_font_get_line_height(&db_font_body));  // one line, or it runs into the app name
  lv_obj_set_pos(g_artist, tx, 62);
  g_app = label(g_root, &db_font_caption, theme::secondary());
  lv_obj_set_width(g_app, tw);
  lv_label_set_long_mode(g_app, LV_LABEL_LONG_DOT);
  lv_obj_set_height(g_app, lv_font_get_line_height(&db_font_caption));
  lv_obj_set_pos(g_app, tx, 88);

  g_bar = lv_bar_create(g_root);
  lv_obj_set_size(g_bar, theme::kContentWidth - 24, 4);
  lv_obj_set_pos(g_bar, 12, 120);
  lv_bar_set_range(g_bar, 0, 1000);
  lv_obj_set_style_bg_color(g_bar, theme::control(), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(g_bar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(g_bar, theme::label(), LV_PART_INDICATOR);
  g_pos = label(g_root, &db_font_caption, theme::secondary());
  lv_obj_set_pos(g_pos, 12, 128);
  g_dur = label(g_root, &db_font_caption, theme::secondary());
  lv_obj_set_width(g_dur, 80);
  lv_obj_set_style_text_align(g_dur, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_pos(g_dur, theme::kContentWidth - 12 - 80, 128);

  lv_obj_t* prev = icon_button(48, ICON_PREV, on_prev, false, nullptr);
  lv_obj_set_pos(prev, kMid - 28 - 24 - 48, 148);
  lv_obj_t* play = icon_button(56, ICON_PLAY, on_play, true, &g_play_icon);
  lv_obj_set_pos(play, kMid - 28, 144);
  lv_obj_t* next = icon_button(48, ICON_NEXT, on_next, false, nullptr);
  lv_obj_set_pos(next, kMid + 28 + 24, 148);

  g_mute_btn = icon_button(40, ICON_VOLUME_LOW, on_mute, false, &g_mute_icon, &db_icons_20);
  lv_obj_set_pos(g_mute_btn, 2, 200);
  g_open_btn = icon_button(36, ICON_OPEN, on_open, false, nullptr, &db_icons_20);
  lv_obj_set_pos(g_open_btn, theme::kContentWidth - 36 - 2, 154);
  lv_obj_t* open_icon = lv_obj_get_child(g_open_btn, 0);
  lv_obj_set_style_text_color(open_icon, theme::secondary(), 0);
  g_vol_hi = label(g_root, &db_icons_20, theme::secondary());
  lv_label_set_text(g_vol_hi, ICON_VOLUME);
  lv_obj_set_pos(g_vol_hi, theme::kContentWidth - 12 - 20, 210);
  g_volume = lv_slider_create(g_root);
  lv_obj_set_size(g_volume, theme::kContentWidth - 2 * 46, 6);
  lv_obj_set_pos(g_volume, 46, 217);
  lv_slider_set_range(g_volume, 0, 100);
  lv_obj_set_ext_click_area(g_volume, 16);
  lv_obj_remove_flag(g_volume, LV_OBJ_FLAG_GESTURE_BUBBLE);  // dragging must not swipe pages
  lv_obj_set_style_bg_color(g_volume, theme::control(), LV_PART_MAIN);
  lv_obj_set_style_bg_color(g_volume, theme::label(), LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(g_volume, theme::label(), LV_PART_KNOB);
  lv_obj_set_style_pad_all(g_volume, 7, LV_PART_KNOB);
  lv_obj_set_style_shadow_width(g_volume, 0, LV_PART_KNOB);
  lv_obj_add_event_cb(g_volume, on_volume, LV_EVENT_VALUE_CHANGED, nullptr);

  g_state = state_view_create(g_root);
  g_state_kind = -1;

  g_open_pill = lv_obj_create(g_root);
  lv_obj_remove_style_all(g_open_pill);
  lv_obj_add_style(g_open_pill, theme::button_style(), 0);
  lv_obj_add_style(g_open_pill, theme::button_pressed_style(), LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(g_open_pill, theme::control(), 0);
  lv_obj_set_style_radius(g_open_pill, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_pad_hor(g_open_pill, 18, 0);
  lv_obj_set_size(g_open_pill, LV_SIZE_CONTENT, 40);
  lv_obj_add_flag(g_open_pill, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_FLOATING));
  lv_obj_remove_flag(g_open_pill, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(g_open_pill, on_open, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* pill_text = label(g_open_pill, &db_font_body, theme::label());
  lv_label_set_text(pill_text, "Open music app");
  lv_obj_center(pill_text);
  lv_obj_align(g_open_pill, LV_ALIGN_BOTTOM_MID, 0, -40);

  render_media();
  render_mute();
  render_state();
  g_tick = lv_timer_create(tick, 50, nullptr);
}

}  // namespace

void page_music_register() {
  pc_presence_init();
  // Allocated once at boot (static .bss is full); never freed, so no fragmentation.
  rgb565_init(g_art, static_cast<uint8_t*>(malloc(kArt * kArt * 2)), kArt, kArt);
  g_media.position_s = g_media.duration_s = -1;
  bus_subscribe(Topic::Media, on_media, nullptr);
  bus_subscribe(Topic::MediaArt, on_art, nullptr);
  bus_subscribe(Topic::Link, on_link, nullptr);
  bus_subscribe(Topic::PcCtl, on_pcctl, nullptr);
  registry_add(PageInfo{"music", "Music", 0xE122 /* music */, 20, create, nullptr, nullptr});
}
