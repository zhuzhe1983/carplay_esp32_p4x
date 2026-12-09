// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
static inline bool corep4x_dma_layout(size_t size, size_t alignment, size_t cache_alignment,
                                      size_t *allocated_size, size_t *allocated_alignment)
{
    if (cache_alignment > alignment) alignment = cache_alignment;
    if (!alignment || (alignment & (alignment - 1u)) || size > SIZE_MAX - (alignment - 1u)) return false;
    *allocated_size = (size + alignment - 1u) & ~(alignment - 1u);
    *allocated_alignment = alignment;
    return true;
}
