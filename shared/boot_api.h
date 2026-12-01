#ifndef SENTINEL_BOOT_API_H
#define SENTINEL_BOOT_API_H
#include <stdbool.h>
bool boot_confirm_running(void);
void watchdog_feed(void);
#endif
