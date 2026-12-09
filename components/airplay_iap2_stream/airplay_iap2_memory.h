/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdlib.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
static inline void *iap2_buffer_alloc(size_t n) {
    return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
#else
static inline void *iap2_buffer_alloc(size_t n) { return calloc(1, n); }
#endif
