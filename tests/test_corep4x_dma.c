#include "corep4x_dma_layout.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
    size_t size, align;
    assert(corep4x_dma_layout(1536,64,128,&size,&align) && size==1536 && align==128);
    assert(corep4x_dma_layout(1600,64,128,&size,&align) && size==1664 && align==128);
    assert(corep4x_dma_layout(64,64,128,&size,&align) && size==128 && align==128);
    assert(corep4x_dma_layout(1537,64,128,&size,&align) && size==1664 && align==128);
    assert(corep4x_dma_layout(1536,256,128,&size,&align) && size==1536 && align==256);
    assert(corep4x_dma_layout(512,64,64,&size,&align) && size==512 && align==64);
    assert(!corep4x_dma_layout(SIZE_MAX,64,128,&size,&align));
    assert(!corep4x_dma_layout(100,192,128,&size,&align));
    puts("CoreP4X DMA: 128-byte external alignment, Hosted pool stride, rounding and overflow passed");
}
