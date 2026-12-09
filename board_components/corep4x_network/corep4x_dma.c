// SPDX-License-Identifier: GPL-3.0-or-later
#include "corep4x_dma_layout.h"
#include "esp_private/esp_cache_private.h"
#include "esp_heap_caps.h"
#include "mempool.h"
void *__real_heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t caps);
/* ESP-Hosted 2.12.9 requests 64-byte DMA alignment. With P4's 128-byte
 * external cache lines, SDMMC rejects those buffers with INVALID_ARG. Raise
 * only external DMA allocations to the actual cache requirement. The Hosted
 * pool's 1536-byte blocks and SDIO's 512-byte transfers already satisfy it. */
void *__wrap_heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t caps)
{
    if ((caps & (MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA)) == (MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA)) {
        size_t cache_alignment;
        if (esp_cache_get_alignment(MALLOC_CAP_SPIRAM, &cache_alignment) != ESP_OK ||
            !corep4x_dma_layout(size, alignment, cache_alignment, &size, &alignment)) return NULL;
    }
    return __real_heap_caps_aligned_alloc(alignment, size, caps);
}
hosted_mempool_t *__real_hosted_mempool_create(hosted_mempool_config_t *config);
hosted_mempool_t *__wrap_hosted_mempool_create(hosted_mempool_config_t *config)
{
    if (!config || config->pre_allocated_mem) return __real_hosted_mempool_create(config);
    hosted_mempool_config_t aligned = *config;
    size_t cache_alignment, block_size, alignment;
    if (esp_cache_get_alignment(MALLOC_CAP_SPIRAM, &cache_alignment) != ESP_OK ||
        !corep4x_dma_layout(config->block_size, config->alignment_in_bytes, cache_alignment,
                            &block_size, &alignment)) return NULL;
    /* The common AP/STA pool uses 1600-byte slots, which otherwise alternate
     * between offsets 0 and 64 within a 128-byte cache line. Fix the stride as
     * well as the backing allocation; SDIO's own 1536-byte slots stay intact. */
    aligned.block_size = block_size; aligned.alignment_in_bytes = alignment;
    return __real_hosted_mempool_create(&aligned);
}
