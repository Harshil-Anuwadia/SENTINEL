#ifndef SENTINEL_FLASH_H
#define SENTINEL_FLASH_H
#include "journal.h"

extern const struct journal flash_journal;
bool slot_erase(enum slot slot);
bool slot_write(enum slot slot, uint32_t offset, const uint8_t *data, uint32_t count);
bool image_valid(struct image_info image);
#endif
