#pragma once
void usb_probe_task(void *arg);

#include "esp_err.h"
esp_err_t tab5_usb_start(void);

#ifdef __cplusplus
extern "C" {
#endif
int tab5_usb_ncm_interface(void);
#if CONFIG_BOARD_M5STACK_COREP4X
void tab5_usb_log_diagnostics(void);
#endif
#ifdef __cplusplus
}
#endif
