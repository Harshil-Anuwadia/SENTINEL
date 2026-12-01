#ifndef SENTINEL_CONSOLE_H
#define SENTINEL_CONSOLE_H
#include "FreeRTOS.h"
#include "task.h"
#include <stdint.h>

void console_start(void);
void console_task(void *arg);
uint32_t console_progress(void);
#endif
