#pragma once
/* Minimal lvgl_port compatibility for the borrowed Nexus BSP.
 * goldfish-nexus: adapted from kern-nexus simulator/platform/bsp_sim/include/esp_lvgl_port.h */
#include "esp_err.h"
#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    int task_priority;
    int task_stack;
    int task_affinity;
    int task_max_sleep_ms;
    unsigned task_stack_caps;
    int timer_period_ms;
} lvgl_port_cfg_t;

esp_err_t lvgl_port_init(const lvgl_port_cfg_t *cfg);
esp_err_t lvgl_port_deinit(void);
bool      lvgl_port_lock(uint32_t timeout_ms);
void      lvgl_port_unlock(void);
void      lvgl_port_flush_ready(lv_display_t *disp);

#ifdef __cplusplus
}
#endif
