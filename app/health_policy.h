#ifndef SENTINEL_HEALTH_POLICY_H
#define SENTINEL_HEALTH_POLICY_H
#include <stdbool.h>
#include <stdint.h>

enum {
    HEALTH_NO_SAMPLES    = 1U << 0,
    HEALTH_NO_CLI        = 1U << 1,
    HEALTH_DMA_ERROR     = 1U << 2,
    HEALTH_ADC_OVERRUN   = 1U << 3,
    HEALTH_BLOCK_LOSS    = 1U << 4,
    HEALTH_IRQ_TIMING    = 1U << 5,
    HEALTH_INJECTED      = 1U << 6,
    HEALTH_CONFIRM_ERROR = 1U << 7
};

/* A 100 ms observation normally spans 15 or 16 complete 64-sample blocks.
 * Eight allows scheduling jitter while requiring sustained useful work. */
static inline uint32_t health_progress(uint32_t blocks, uint32_t previous_blocks,
                                      uint32_t cli, uint32_t previous_cli)
{
    uint32_t flags = 0;
    if (blocks - previous_blocks < 8U) flags |= HEALTH_NO_SAMPLES;
    if (cli == previous_cli) flags |= HEALTH_NO_CLI;
    return flags;
}
#endif
