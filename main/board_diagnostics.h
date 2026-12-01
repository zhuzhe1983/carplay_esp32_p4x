// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 仅用于显式启用的硬件自检版本，不建立或模拟 CarPlay 会话。 */
esp_err_t sila_board_diagnostics(void);

#ifdef __cplusplus
}
#endif
