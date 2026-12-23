// LVGL 9 configuration for DeskYolk. Unlisted options use LVGL defaults.
#if 1
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 16
#ifndef LV_USE_STDLIB_MALLOC  // the simulator's ASAN build uses the C library's
#define LV_USE_STDLIB_MALLOC LV_STDLIB_BUILTIN
#endif
#ifndef LV_MEM_SIZE
#define LV_MEM_SIZE (56 * 1024U)
#endif
#define LV_DEF_REFR_PERIOD 20
#define LV_DPI_DEF 143
#define LV_USE_OS LV_OS_NONE

#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 1

#define LV_USE_ASSERT_NULL 1
#define LV_USE_ASSERT_MALLOC 1
// The default handler spins forever; restarting beats a frozen screen.
#define LV_ASSERT_HANDLER_INCLUDE <stdlib.h>
#define LV_ASSERT_HANDLER abort();

// Dimmed widgets are drawn through a layer of this size from the pool above. LVGL
// waits forever for one it can't allocate, so ask for far less than the 24 KB default.
#define LV_DRAW_LAYER_SIMPLE_BUF_SIZE (6 * 1024)

#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_DEFAULT &lv_font_montserrat_14

#define LV_USE_THEME_DEFAULT 1
#define LV_THEME_DEFAULT_DARK 1

#define LV_USE_SNAPSHOT 0
#define LV_USE_SYSMON 0
#define LV_BUILD_EXAMPLES 0
#define LV_USE_DEMO_WIDGETS 0

#endif
#endif
