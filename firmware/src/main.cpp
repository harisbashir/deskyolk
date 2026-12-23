#include <Arduino.h>
#include <lvgl.h>

#include "hal/backlight.h"
#include "hal/display.h"
#include "pages/pages.h"
#include "services/bambu.h"
#include "services/companion_link.h"
#include "services/env.h"
#include "services/goal_timers.h"
#include "services/moonraker.h"
#include "services/settings.h"
#include "services/wifi_setup.h"
#include "ui/device_sheet.h"
#include "ui/pair_sheet.h"
#include "ui/shell.h"
#include "ui/timer_alert.h"
#include "ui/theme.h"

// The 8 KB default leaves about 1 KB while the printer view draws.
SET_LOOP_TASK_STACK_SIZE(12 * 1024);

void setup() {
  Serial.setRxBufferSize(4096);  // USB transport: a config line can be ~1.5 KB
  Serial.begin(921600);
  settings_load();
  display_begin();
  backlight_begin();
  timer_alert_init();
  env_begin();
  theme::apply(lv_display_get_default());
  pages_register_all();
  shell_create();
  shell_set_rail_hold(device_sheet_show);
  wifi_setup_begin();
  pair_sheet_init();
  companion_link_begin();
  moonraker_begin();
  Serial.println("deskyolk ready");
}

void loop() {
  wifi_setup_loop();
  companion_link_loop();
  moonraker_loop();
  env_loop();
  goal_timers_loop();
  backlight_loop();
  display_loop();
  delay(5);
}
