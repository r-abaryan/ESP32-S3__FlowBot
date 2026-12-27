/* Host-side LVGL config for FlowBot (pinned LVGL 8.3.11, 320x240 RGB565).
 * Only pins what the host harness needs; every other symbol keeps its
 * LVGL default so the vendored sources compile unmodified:
 *  - 16-bit colour (matches the device panel, no byte swap on host),
 *  - 64 KiB LVGL heap (image-cache-free view needs widget + draw heap),
 *  - manual ticks (the harness calls lv_tick_inc explicitly),
 *  - software rendering, no logging, no demos/examples.
 */
#ifndef LV_CONF_H
#define LV_CONF_H

#include <stdint.h>

#define LV_COLOR_DEPTH 16
#define LV_COLOR_16_SWAP 0
#define LV_COLOR_SCREEN_TRANSP 0

#define LV_MEM_CUSTOM 0
#define LV_MEM_SIZE (64U * 1024U)

#define LV_DISP_DEF_REFR_PERIOD 30
#define LV_INDEV_DEF_READ_PERIOD 30

#define LV_TICK_CUSTOM 0

#define LV_USE_LOG 0
#define LV_USE_GPU_SDL 0

#define LV_USE_DEMO_WIDGETS 0
#define LV_BUILD_EXAMPLES 0

#endif /* LV_CONF_H */
