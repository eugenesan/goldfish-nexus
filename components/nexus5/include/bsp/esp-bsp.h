#pragma once
/* Minimal BSP API for the borrowed Nexus BSP (no ESP-IDF headers).
 * goldfish-nexus: adapted from kern-nexus simulator/platform/bsp_sim/include/bsp/esp-bsp.h */
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif
typedef void *i2c_master_bus_handle_t;

lv_display_t *bsp_display_start(void);
bool          bsp_display_lock(uint32_t timeout_ms);
void          bsp_display_unlock(void);

esp_err_t bsp_display_brightness_init(void);
esp_err_t bsp_display_brightness_set(int brightness_percent);
esp_err_t bsp_display_backlight_on(void);
esp_err_t bsp_display_backlight_off(void);
void      bsp_display_scrub_buffers(void);
void      bsp_display_blit_l8_rot90cw(const unsigned char *src, int src_w,
                                      int src_h, int dst_x, int dst_y);
/* Native camera preview (goldfish-nexus scan screens): while active, the
 * LVGL flush blits the pending sensor-orientation square frame into the
 * logical preview rect straight into fb0 (90 deg CW rotation, optional
 * upright crop/flip180), then restores registered LVGL overlay rects
 * (logical x,y,w,h; corner brackets, zoom chip) from the logical buffer.
 * This mirrors kern-nexus's direct fb preview: no LVGL image scaling and
 * no whole-screen logical preview write for the camera rect. */
void      bsp_display_native_preview_set(bool active);
void      bsp_display_native_preview_overlays(const int *rects, int nrects);
void      bsp_display_native_preview_frame(const unsigned char *src,
                                           int src_w, int src_h,
                                           int crop_x, int crop_y,
                                           int crop_w, int crop_h,
                                           int dst_x, int dst_y,
                                           int dst_w, int dst_h,
                                           bool flip180);

esp_err_t bsp_wifi_coproc_disable(void);
esp_err_t bsp_i2c_init(void);
esp_err_t bsp_i2c_deinit(void);
i2c_master_bus_handle_t bsp_i2c_get_handle(void);

#ifdef __cplusplus
}
#endif
