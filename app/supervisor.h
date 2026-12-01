#ifndef SENTINEL_SUPERVISOR_H
#define SENTINEL_SUPERVISOR_H
#include "FreeRTOS.h"
#include "task.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t faults, reset_flags, awake_permille, gaps, gap_us;
    bool confirmed;
} supervisor_status_t;

enum { EVENT_RESET, EVENT_CONFIRMED, EVENT_HEALTH_FAILURE, EVENT_STALL };
typedef struct { uint32_t tick, arg; unsigned kind; } app_event_t;
enum { EVENT_CAPACITY = 8 };
void supervisor_status(supervisor_status_t *out);
unsigned supervisor_log(app_event_t *out);
void supervisor_stall(void);
extern TaskHandle_t sensor_handle, supervisor_handle, cli_handle;
#endif
