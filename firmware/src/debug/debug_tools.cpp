#include "debug/debug_tools.h"

#ifndef DB_DEBUG_TOOLS
void debug_command(const char*) {}
#else
#include <Arduino.h>
#include <lvgl.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "bus.h"
#include "hal/display.h"
#include "protocol.h"
#include "services/bambu.h"
#include "services/companion_link.h"
#include "services/env.h"
#include "services/goal_timers.h"
#include "services/moonraker.h"
#include "services/pc_ctl.h"
#include "services/printers.h"
#include "services/settings.h"
#include "ui/shell.h"
#include "ui/timer_alert.h"

namespace {

int g_mode = -1;
lv_timer_t* g_feed = nullptr;

PcStats demo_stats() {
  PcStats s{};
  if (g_mode == 2) {
    s.cpu_load = 100;
    s.gpu_load = 100;
    s.ram_used_mb = 65536;
    s.ram_total_mb = 65536;
  } else {
    s.cpu_load = 23;
    s.gpu_load = 61;
    s.ram_used_mb = 14200;
    s.ram_total_mb = 32768;
  }
  s.cpu_temp = 58;
  s.gpu_temp = 66;
  s.vram_used_mb = 5300;
  s.vram_total_mb = 12288;
  s.cpu_fan_rpm = 1180;
  s.gpu_fan_rpm = g_mode == 2 ? 0 : 1450;
  snprintf(s.gpu_name, sizeof s.gpu_name, "RTX 4070");
  return s;
}

void feed(lv_timer_t*) {
  const PcStats s = demo_stats();
  bus_publish(Topic::PcStats, &s);
}

void demo(int mode) {
  g_mode = mode;
  if (g_feed) {
    lv_timer_delete(g_feed);
    g_feed = nullptr;
  }
  LinkState link{};
  link.connected = link.authed = mode != 0;
  link.usb = true;
  bus_publish(Topic::Link, &link);
  if (mode != 0) {
    feed(nullptr);
    g_feed = lv_timer_create(feed, 1000, nullptr);
  }

  EnvMsg env{};
  env.now = 1797379200LL + 19 * 3600 + 37 * 60;  // 14:37 at UTC-5
  env.utc_offset_s = -5 * 3600;
  env.h24 = mode != 1;
  env.has_wx = true;
  env.temp = mode == 2 ? -12 : 34;
  env.hi = mode == 2 ? -3 : 38;
  env.lo = mode == 2 ? -18 : 27;
  env.kind = mode == 2 ? WeatherKind::Storm : WeatherKind::Partly;
  env.day = true;
  env_set(env);

  PcCtlMsg pc{};
  pc.has_mic = true;
  pc.mic_muted = mode == 2;
  pc.muted = mode == 2;
  snprintf(pc.out, sizeof pc.out, "%s",
           mode == 2 ? "Speakers (Realtek High Definition Audio)" : "Headphones");
  pc.home[0] = PcAction::Mic;
  pc.home[1] = mode == 2 ? PcAction::Sleep : PcAction::Output;
  pc.home[2] = mode == 2 ? PcAction::Screenshot : PcAction::Lock;
  pc_ctl_set(pc);  // has_mac stays false: nothing is written to NVS

  Media m{};
  snprintf(m.title, sizeof m.title, "Demo track");
  snprintf(m.artist, sizeof m.artist, "Demo artist");
  snprintf(m.app, sizeof m.app, "Spotify");
  m.playing = true;
  m.position_s = 75;
  m.duration_s = 210;
  m.volume = mode == 2 ? 100 : 42;
  bus_publish(Topic::Media, &m);

  // A RAM-only printer list (nothing saved, nothing connects) with demo states.
  PrinterList& list = settings().printers;
  list = PrinterList{};
  const struct { PrinterKind kind; const char* name; } demo_printers[] = {
      {PrinterKind::Klipper, "Sovol SV06"}, {PrinterKind::Bambu, "P1S"},
      {PrinterKind::Klipper, "Voron 2.4"},  {PrinterKind::Klipper, "Ender 3"},
  };
  for (const auto& d : demo_printers) {
    PrinterSlot& s = list.slots[list.count++];
    s.kind = d.kind;
    snprintf(s.name, sizeof s.name, "%s", d.name);
  }
  printers_publish(kAllPrinters);

  PrinterState p{};
  p.phase = mode == 1 ? PrintPhase::Printing : (mode == 2 ? PrintPhase::Paused : PrintPhase::Standby);
  p.progress = mode == 2 ? 1.0f : 0.42f;
  p.eta_s = mode == 2 ? 100 * 3600 : 41 * 60;
  p.elapsed_s = 1800;
  p.nozzle = 215.0f;
  p.bed = 60.0f;
  snprintf(p.filename, sizeof p.filename, "benchy.gcode");
  moonraker_debug_set(0, p);
  PrinterState idle{};
  idle.phase = PrintPhase::Standby;
  idle.nozzle = 24.0f;
  idle.bed = 23.0f;
  moonraker_debug_set(2, idle);
  PrinterState off{};
  off.phase = PrintPhase::Offline;
  moonraker_debug_set(3, off);

  BambuState b{};
  b.phase = mode == 1 ? BambuPhase::Printing : (mode == 2 ? BambuPhase::Failed : BambuPhase::Idle);
  b.percent = mode == 1 ? 87 : 0;
  b.remaining_min = mode == 1 ? 12 : -1;
  b.token_expired = false;
  bambu_set(1, b);
  Serial.printf("DBG demo %d\n", mode);
}

}  // namespace

void debug_command(const char* line) {
  char cmd[16] = "";
  char arg[48] = "";
  int n = 0;
  sscanf(line, "#%15s %47[^\n]%n", cmd, arg, &n);
  if (strcmp(cmd, "page") == 0) {
    shell_show_page(arg);
  } else if (strcmp(cmd, "snap") == 0) {
    display_snap(arg[0] ? arg : "snap");
  } else if (strcmp(cmd, "demo") == 0) {
    demo(arg[0] ? atoi(arg) : 1);
  } else if (strcmp(cmd, "timer") == 0) {
    int i = 0, secs = 0;
    sscanf(arg, "%d %d", &i, &secs);
    if (i >= 0 && i < kGoalTimers) goal_timer_start(i, static_cast<uint32_t>(secs) * 1000U);
  } else if (strcmp(cmd, "alert") == 0) {
    timer_alert_show(arg[0] ? arg : "10 min done");
  } else if (strcmp(cmd, "mem") == 0) {
    Serial.printf("DBG heap free %u min %u largest %u\n", ESP.getFreeHeap(), ESP.getMinFreeHeap(),
                  ESP.getMaxAllocHeap());
  } else {
    Serial.printf("DBG unknown %s\n", cmd);
  }
}
#endif
