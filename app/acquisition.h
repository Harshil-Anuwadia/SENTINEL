#ifndef SENTINEL_ACQUISITION_H
#define SENTINEL_ACQUISITION_H
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"

typedef struct {
    uint32_t blocks, dropped, dma_errors, timing_faults, max_irq_gap_us, max_dsp_us;
    uint16_t minimum, maximum, mean;
} acquisition_stats_t;

void acquisition_start(TaskHandle_t consumer);
void acquisition_pause(void);
void acquisition_task(void *unused);
void acquisition_snapshot(acquisition_stats_t *out);
uint32_t acquisition_faults(void);
#endif
