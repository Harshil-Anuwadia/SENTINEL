#ifndef SENTINEL_PROTOCOL_H
#define SENTINEL_PROTOCOL_H
#include <stdbool.h>
#include <stdint.h>

struct session {
    uint32_t length, offset, crc;
    char slot;
    bool active;
};
const char *protocol_line(struct session *session, const char *line);
char upload_target(void);
bool upload_begin(char slot);
bool upload_write(char slot, uint32_t offset, const uint8_t *data, uint32_t size);
bool upload_end(char slot, uint32_t size, uint32_t crc);
#endif
