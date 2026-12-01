#ifndef SENTINEL_FAULT_H
#define SENTINEL_FAULT_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t pc, lr, cfsr, hfsr;
} fault_snapshot_t;

bool fault_read(fault_snapshot_t *out);
#endif
