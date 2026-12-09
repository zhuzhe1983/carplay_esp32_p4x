// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#if CONFIG_BOARD_M5STACK_COREP4X
#define BSP_BOARD_NAME "M5Stack CoreP4X"
#define BSP_CARPLAY_NAME "CoreP4X CarPlay"
#define BSP_SETTINGS_TITLE "CoreP4X Settings"
#define BSP_LCD_H_RES 480
#define BSP_LCD_V_RES 480
#define BSP_LCD_ROTATION_DEGREES 180
#else
#define BSP_BOARD_NAME "Sila P4C5 6.2in"
#define BSP_CARPLAY_NAME "Sila CarPlay"
#define BSP_SETTINGS_TITLE "Sila Settings"
#define BSP_LCD_H_RES 452
#define BSP_LCD_V_RES 1280
#define BSP_LCD_ROTATION_DEGREES 90
#endif
#define BSP_LCD_BYTES_PER_PIXEL 3
