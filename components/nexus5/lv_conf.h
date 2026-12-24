/**
 * LVGL configuration for goldfish-nexus on the LG Nexus 5.
 *
 * Based on Goldfish's own firmware/include/lv_conf.h (single-threaded LVGL,
 * built-in TLSF allocator so ui.cpp's lv_tlsf_block_size() scrubbing works)
 * and kern-nexus's Nexus 5 lv_conf.h (32-bit XRGB8888 output, evdev input).
 */
#ifndef LV_CONF_H
#define LV_CONF_H

/*====================
   COLOR SETTINGS
 *====================*/

#define LV_COLOR_DEPTH 32

/*=========================
   STDLIB WRAPPER SETTINGS
 *=========================*/

#define LV_USE_STDLIB_MALLOC    LV_STDLIB_BUILTIN
#define LV_MEM_SIZE             (512U * 1024U)   /* Goldfish scrubs freed blocks via lv_tlsf_block_size() */
#define LV_USE_STDLIB_STRING    LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF   LV_STDLIB_CLIB

/*====================
   HAL SETTINGS
 *====================*/

#define LV_DEF_REFR_PERIOD 15
#define LV_DPI_DEF 130

/*=================
 * OPERATING SYSTEM
 *=================*/

/* Goldfish drives LVGL from one main thread (platform_parallel never enters
 * LVGL); LV_OS_NONE draws synchronously and avoids LVGL's pthread render
 * thread fighting the 4-byte-aligned built-in heap on ARM. */
#define LV_USE_OS LV_OS_NONE

/*========================
   RENDERING CONFIGURATION
 *========================*/

#define LV_DRAW_SW_DRAW_UNIT_CNT 1

/*=======================
   FEATURE CONFIGURATION
 *=======================*/

#define LV_FONT_MONTSERRAT_8 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_DEFAULT &lv_font_montserrat_14

#define LV_USE_LOG 0
#define LV_USE_ASSERT_NULL 1
#define LV_USE_ASSERT_MALLOC 1

/*==================
 * WIDGETS
 *==================*/

#define LV_USE_CANVAS 1

/*==================
 * EXTRAS
 *==================*/

#define LV_USE_QRCODE 1
#define LV_USE_THEME_DEFAULT 1
#define LV_THEME_DEFAULT_DARK 1

/*====================
 * DEMOS AND EXAMPLES
 *====================*/

#define LV_BUILD_EXAMPLES 0

/*===================
 * DISPLAY / INPUT DRIVERS
 *===================*/

#define LV_USE_SDL 0
#define LV_USE_LINUX_FBDEV 0
#define LV_USE_EVDEV 1

#endif /* LV_CONF_H */
