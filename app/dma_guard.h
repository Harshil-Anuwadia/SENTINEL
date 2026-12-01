#ifndef SENTINEL_DMA_GUARD_H
#define SENTINEL_DMA_GUARD_H
#include <stdbool.h>
#include <stdint.h>

enum { SAMPLE_RATE = 10000, BLOCK_SAMPLES = 64, BLOCK_US = 1000000 * BLOCK_SAMPLES / SAMPLE_RATE };

/* Sticky TC represents at least one edge. A repeated CT or an excessive gap
 * makes the number of actual blocks ambiguous, irrespective of DSP speed. */
static inline bool dma_timing_suspect(uint32_t previous_bank, uint32_t active_bank,
                                      uint32_t irq_gap_us)
{
    return previous_bank == active_bank || irq_gap_us > BLOCK_US + BLOCK_US / 2U;
}

/* Check a candidate result while the DMA interrupt is masked. Hardware can
 * still advance. A pending flag catches a wrap even when CT has toggled back. */
static inline bool dma_window_valid(uint32_t expected_seq, uint32_t current_seq,
                                    uint32_t expected_ct, uint32_t current_ct,
                                    bool pending, uint32_t elapsed_us)
{
    return expected_seq == current_seq && expected_ct == current_ct &&
           !pending && elapsed_us < BLOCK_US;
}
#endif
