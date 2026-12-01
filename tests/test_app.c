#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "dma_guard.h"
#include "health_policy.h"

int main(void)
{
    /* Task captured CT=1, so it may read M0 for this generation only. */
    assert(dma_window_valid(9, 9, 1, 1, false, 24));
    assert(!dma_window_valid(9, 10, 1, 0, false, 30)); /* IRQ preempted */
    assert(!dma_window_valid(9, 9, 1, 0, true, 30));   /* IRQ masked */
    assert(!dma_window_valid(9, 11, 1, 1, false, 1));  /* CT toggled twice */
    assert(!dma_window_valid(9, 9, 1, 1, true, 50));   /* Sticky TC */
    assert(!dma_window_valid(9, 9, 1, 1, false, BLOCK_US));
    assert(dma_window_valid(UINT32_MAX, UINT32_MAX, 0, 0, false, 1));
    assert(!dma_window_valid(UINT32_MAX, 0, 0, 1, false, 1));

    assert(!dma_timing_suspect(1, 0, BLOCK_US));
    assert(dma_timing_suspect(1, 1, BLOCK_US));
    assert(dma_timing_suspect(1, 0, 3 * BLOCK_US));
    assert(health_progress(31, 16, 8, 7) == 0);
    assert(health_progress(10, 3, 8, 7) == HEALTH_NO_SAMPLES);
    assert(health_progress(10, 2, 7, 7) == HEALTH_NO_CLI);
    assert(health_progress(3, 3, 0, 0) == (HEALTH_NO_SAMPLES | HEALTH_NO_CLI));
    assert(health_progress(4, UINT32_MAX - 3U, 0, UINT32_MAX) == 0);
    puts("PASS: 16 DMA ownership, IRQ timing and health progress checks");
}
