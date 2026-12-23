// Apps page: up to six app launchers set up in DeskYolk on the PC (top two
// rows), then six PC actions: mic, output, snip, lock, sleep and Wake-on-LAN.
#include <Arduino.h>
#include <lvgl.h>

#include <cstdio>

#include "bus.h"
#include "page_registry.h"
#include "pages/pages.h"
#include "pages/pc_presence.h"
#include "protocol.h"
#include "services/companion_link.h"
#include "services/pc_ctl.h"
#include "services/settings.h"
#include "ui/rgb565.h"
#include "ui/theme.h"
#include "ui/widgets/banner.h"
#include "ui/widgets/confirm_sheet.h"

namespace {

constexpr int kIconSrc = 48, kIcon = 28;
constexpr int kM = 6, kGap = 6, kSection = 12;  // space between the apps and the actions
constexpr int kTileW = (theme::kContentWidth - 2 * kM - 2 * kGap) / 3;  // 85
constexpr int kTileH = (240 - 2 * kM - 2 * kGap - kSection) / 4;        // 51
constexpr int kAppsY = kM;
constexpr int kActionsY = kAppsY + 2 * kTileH + kGap + kSection;          // 126
constexpr int kIconY = 3, kNameY = 33;

enum Action { kMic, kOutput, kSnip, kLock, kSleep, kWake, kActions };

struct Tile {
  lv_obj_t* btn;
  lv_obj_t* glyph;  // icon font glyph (apps: fallback until the bitmap arrives)
  lv_obj_t* image;  // apps only
  lv_obj_t* name;
};

AppList g_apps{};
Rgb565Image g_icons[6];
bool g_have_apps = false;

lv_obj_t* g_root = nullptr;
lv_obj_t* g_no_apps = nullptr;
Tile g_app_tiles[6];
Tile g_action_tiles[kActions];
lv_timer_t* g_tick = nullptr;
bool g_pc_on = false;    // the PC app is connected: apps can launch
bool g_pc_live = false;  // ... and it sends its control state: actions work

lv_obj_t* label(lv_obj_t* parent, const lv_font_t* font, lv_color_t color, const char* text = "") {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, color, 0);
  lv_label_set_text(l, text);
  return l;
}

// Unavailable tiles are drawn in faded colours rather than with style opacity:
// an opacity layer per tile can run LVGL out of draw memory.
lv_color_t fade(lv_color_t c, bool enabled) { return enabled ? c : lv_color_mix(c, theme::card(), LV_OPA_40); }

Tile make_tile(int x, int y, lv_event_cb_t cb, intptr_t id, const char* glyph, const char* name) {
  Tile t{};
  t.btn = lv_obj_create(g_root);
  lv_obj_remove_style_all(t.btn);
  lv_obj_add_style(t.btn, theme::button_style(), 0);
  lv_obj_add_style(t.btn, theme::button_pressed_style(), LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(t.btn, theme::card(), 0);
  lv_obj_set_style_min_width(t.btn, 0, 0);
  lv_obj_set_style_pad_all(t.btn, 0, 0);
  lv_obj_set_size(t.btn, kTileW, kTileH);
  lv_obj_set_pos(t.btn, x, y);
  lv_obj_add_flag(t.btn, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(t.btn, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(t.btn, cb, LV_EVENT_CLICKED, reinterpret_cast<void*>(id));

  t.glyph = label(t.btn, &db_icons_28, theme::label(), glyph);
  lv_obj_align(t.glyph, LV_ALIGN_TOP_MID, 0, kIconY);
  t.name = label(t.btn, &db_font_caption, theme::label(), name);
  lv_obj_set_width(t.name, kTileW - 8);
  lv_label_set_long_mode(t.name, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_align(t.name, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(t.name, LV_ALIGN_TOP_MID, 0, kNameY);
  return t;
}

int col_x(int col) { return kM + col * (kTileW + kGap); }

void flash(Tile& tile) {
  lv_obj_t* btn = tile.btn;
  // In-place feedback: a short accent outline says the command was sent.
  lv_obj_set_style_outline_width(btn, 2, 0);
  lv_obj_set_style_outline_color(btn, theme::accent(), 0);
  lv_obj_set_style_outline_pad(btn, 0, 0);
  lv_timer_t* t = lv_timer_create([](lv_timer_t* t) {
    lv_obj_t* b = static_cast<Tile*>(lv_timer_get_user_data(t))->btn;
    if (b) lv_obj_set_style_outline_width(b, 0, 0);  // null: the page was left meanwhile
  }, 600, &tile);
  lv_timer_set_repeat_count(t, 1);
}

bool send(const char* cmd, int32_t value = -1) {
  if (companion_send_cmd(cmd, value)) return true;
  banner_show("PC not connected", theme::control(), 2000);
  return false;
}

// ---- apps ----------------------------------------------------------------------

void on_app(lv_event_t* e) {
  const int i = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  if (i >= g_apps.count) return;
  if (!g_pc_on) {
    banner_show("PC not connected", theme::control(), 2000);
    return;
  }
  if (send("app.launch", g_apps.slots[i].slot)) flash(g_app_tiles[i]);
}

void render_app(int i) {
  Tile& t = g_app_tiles[i];
  const bool on = g_pc_on;
  if (g_icons[i].loaded) {
    lv_image_set_src(t.image, &g_icons[i].dsc);
    lv_obj_set_style_image_opa(t.image, on ? LV_OPA_COVER : LV_OPA_40, 0);
    lv_obj_remove_flag(t.image, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(t.glyph, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(t.image, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(t.glyph, LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_set_style_text_color(t.glyph, fade(theme::secondary(), on), 0);
  lv_obj_set_style_text_color(t.name, fade(theme::label(), on), 0);
}

void render_apps() {
  if (!g_root) return;
  for (int i = 0; i < 6; ++i) {
    if (i < g_apps.count) {
      lv_obj_remove_flag(g_app_tiles[i].btn, LV_OBJ_FLAG_HIDDEN);
      lv_label_set_text(g_app_tiles[i].name, g_apps.slots[i].name);
      render_app(i);
    } else {
      lv_obj_add_flag(g_app_tiles[i].btn, LV_OBJ_FLAG_HIDDEN);
    }
  }
  if (g_apps.count == 0) {
    lv_label_set_text(g_no_apps, g_have_apps ? "Add apps in DeskYolk on your PC, under Settings \xE2\x80\xBA Apps."
                                             : "Apps you add in DeskYolk on your PC show here.");
    lv_obj_remove_flag(g_no_apps, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(g_no_apps, LV_OBJ_FLAG_HIDDEN);
  }
}

void load_icon(int i) {
  char path[32];
  snprintf(path, sizeof path, "/icons/%lu.bin", static_cast<unsigned long>(g_apps.slots[i].icon_id));
  g_icons[i].loaded = false;
  if (g_apps.slots[i].icon_id != 0) rgb565_load(g_icons[i], path, kIconSrc, kIconSrc);
}

// ---- actions -------------------------------------------------------------------

void set_action(Action a, const char* icon, lv_color_t icon_color, const char* name, bool enabled) {
  Tile& t = g_action_tiles[a];
  lv_label_set_text(t.glyph, icon);
  lv_obj_set_style_text_color(t.glyph, fade(icon_color, enabled), 0);
  if (name) lv_label_set_text(t.name, name);
  lv_obj_set_style_text_color(t.name, fade(theme::label(), enabled), 0);
}

void render_actions() {
  if (!g_root) return;
  const PcCtlMsg& st = pc_ctl_state();
  const bool known = pc_ctl_known();
  const bool on = g_pc_live;
  const bool mic_off = known && st.has_mic && st.mic_muted;
  set_action(kMic, mic_off ? ICON_MIC_OFF : ICON_MIC, mic_off ? theme::destructive() : theme::label(),
             mic_off ? "Mic off" : "Mic", on);
  set_action(kOutput, ICON_SPEAKER, theme::label(), known && st.out[0] ? st.out : "Output", on);
  set_action(kSnip, ICON_SCISSORS, theme::label(), nullptr, on);
  set_action(kLock, ICON_LOCK, theme::label(), nullptr, on);
  set_action(kSleep, ICON_MOON, theme::label(), nullptr, on);
  const bool wake_ok = !pc_presence_connected() && pc_ctl_can_wake();
  set_action(kWake, ICON_POWER, wake_ok ? theme::ok() : theme::label(), nullptr, wake_ok);
}

void on_sleep_confirm(void*) { send(pc_action_cmd(PcAction::Sleep)); }

void on_action(lv_event_t* e) {
  const Action a = static_cast<Action>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  if (a == kWake) {
    if (pc_presence_connected()) {
      banner_show("PC is on", theme::control(), 2000);
      return;
    }
    if (!pc_ctl_can_wake()) {
      banner_show(settings().has_wol_mac ? "Wake PC needs Wi-Fi" : "Connect the PC once first", theme::control(), 2500);
      return;
    }
    if (pc_ctl_wake()) banner_show("Wake signal sent", theme::ok(), 2500);
    else banner_show("Couldn't send wake signal", theme::destructive(), 2500);
    return;
  }
  if (!g_pc_live) {
    banner_show(pc_presence_connected() ? "Update DeskYolk on your PC" : "PC not connected", theme::control(), 2500);
    return;
  }
  if (a == kMic && pc_ctl_known() && !pc_ctl_state().has_mic) {
    banner_show("No microphone on the PC", theme::control(), 2000);
    return;
  }
  const char* cmd = nullptr;
  switch (a) {
    case kMic: cmd = pc_action_cmd(PcAction::Mic); break;
    case kOutput: cmd = pc_action_cmd(PcAction::Output); break;
    case kSnip: cmd = pc_action_cmd(PcAction::Screenshot); break;
    case kLock: cmd = pc_action_cmd(PcAction::Lock); break;
    case kSleep:
      confirm_sheet_show("Put PC to sleep?", "Wake it from the Apps page.", "Sleep", false, on_sleep_confirm, nullptr);
      return;
    default: return;
  }
  if (send(cmd)) flash(g_action_tiles[a]);
}

// ---- wiring --------------------------------------------------------------------

void refresh() {
  if (!g_root) return;
  const bool pc_on = pc_presence_connected();
  const bool pc_live = pc_on && pc_ctl_known();
  if (pc_on != g_pc_on) {
    g_pc_on = pc_on;
    for (int i = 0; i < g_apps.count; ++i) render_app(i);
  }
  g_pc_live = pc_live;
  render_actions();  // Wi-Fi state (for Wake) has no topic here; cheap to redo
}

void on_apps(Topic, const void* p, void*) {
  g_apps = *static_cast<const AppList*>(p);
  g_have_apps = true;
  for (int i = 0; i < g_apps.count; ++i) load_icon(i);
  render_apps();
}

void on_icon(Topic, const void* p, void*) {
  const uint32_t id = static_cast<const ImageReady*>(p)->id;
  for (int i = 0; i < g_apps.count; ++i) {
    if (g_apps.slots[i].icon_id != id) continue;
    load_icon(i);
    if (g_root) render_app(i);
  }
}

void on_change(Topic, const void*, void*) { refresh(); }

void tick(lv_timer_t*) { refresh(); }

// The shell deletes the page when it is left; everything below is built again on return.
void on_deleted(lv_event_t*) {
  lv_timer_delete(g_tick);
  g_tick = nullptr;
  g_root = g_no_apps = nullptr;
  for (Tile& t : g_app_tiles) t = Tile{};
  for (Tile& t : g_action_tiles) t = Tile{};
}

void create(void* parent) {
  g_root = static_cast<lv_obj_t*>(parent);
  lv_obj_add_event_cb(g_root, on_deleted, LV_EVENT_DELETE, nullptr);
  for (int i = 0; i < 6; ++i) {
    g_app_tiles[i] = make_tile(col_x(i % 3), kAppsY + (i / 3) * (kTileH + kGap), on_app, i, ICON_APP, "");
    g_app_tiles[i].image = lv_image_create(g_app_tiles[i].btn);
    lv_obj_align(g_app_tiles[i].image, LV_ALIGN_TOP_MID, 0, kIconY);
    lv_obj_add_flag(g_app_tiles[i].image, LV_OBJ_FLAG_HIDDEN);
  }
  g_no_apps = label(g_root, &db_font_body, theme::secondary());
  lv_obj_set_width(g_no_apps, theme::kContentWidth - 4 * kM);
  lv_label_set_long_mode(g_no_apps, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(g_no_apps, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(g_no_apps, LV_ALIGN_TOP_MID, 0, kAppsY + kTileH / 2);

  static const char* const kNames[kActions] = {"Mic", "Output", "Snip", "Lock", "Sleep", "Wake PC"};
  for (int a = 0; a < kActions; ++a)
    g_action_tiles[a] =
        make_tile(col_x(a % 3), kActionsY + (a / 3) * (kTileH + kGap), on_action, a, ICON_POWER, kNames[a]);

  g_pc_on = pc_presence_connected();
  g_pc_live = g_pc_on && pc_ctl_known();
  render_apps();
  render_actions();
  g_tick = lv_timer_create(tick, 500, nullptr);
}

}  // namespace

void page_apps_register() {
  pc_presence_init();
  // Allocated once at boot (static .bss is full); never freed, so no fragmentation.
  auto* px = static_cast<uint8_t*>(malloc(6 * kIcon * kIcon * 2));
  for (int i = 0; i < 6; ++i) rgb565_init(g_icons[i], px ? px + i * kIcon * kIcon * 2 : nullptr, kIcon, kIcon);
  bus_subscribe(Topic::Apps, on_apps, nullptr);
  bus_subscribe(Topic::AppIcon, on_icon, nullptr);
  bus_subscribe(Topic::PcCtl, on_change, nullptr);
  bus_subscribe(Topic::Link, on_change, nullptr);
  registry_add(PageInfo{"apps", "Apps", 0xE0FF /* layout-grid */, 15, create, nullptr, nullptr});
}
