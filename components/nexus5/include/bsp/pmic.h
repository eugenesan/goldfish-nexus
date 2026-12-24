#pragma once
/* Minimal PMIC interface for the borrowed Nexus BSP.
 * goldfish-nexus: adapted from kern-nexus simulator/platform/bsp_sim/include/bsp/pmic.h */
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef enum {
  BSP_PMIC_CHG_ABSENT,
  BSP_PMIC_CHG_DISCHARGING,
  BSP_PMIC_CHG_CHARGING,
  BSP_PMIC_CHG_FULL,
} bsp_pmic_chg_t;

esp_err_t bsp_pmic_init(void);
esp_err_t bsp_pmic_power_off(void);
esp_err_t bsp_pmic_get_battery_percent(uint8_t *pct);
esp_err_t bsp_pmic_get_battery_mv(uint16_t *mv);
esp_err_t bsp_pmic_get_charge_status(bsp_pmic_chg_t *status);
bool bsp_pmic_is_vbus_present(void);
bool bsp_pmic_is_available(void);
bool bsp_pmic_can_power_off(void);

#ifdef __cplusplus
}
#endif
