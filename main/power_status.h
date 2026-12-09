#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Read the selected board's PMIC without changing charging or power policy. */
esp_err_t tab5_power_init(void);

/* Log the available PMIC status or battery voltage. */
void tab5_power_log(void);

#ifdef __cplusplus
}
#endif
