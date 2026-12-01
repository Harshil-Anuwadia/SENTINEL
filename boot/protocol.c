#include "protocol.h"
#include "journal.h"
#include <string.h>

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool decimal_field(const char **text, uint32_t *value)
{
    const char *p = *text;
    uint32_t number = 0;
    if (*p < '0' || *p > '9') return false;
    do {
        unsigned digit = (unsigned)(*p++ - '0');
        if (number > (UINT32_MAX - digit) / 10u) return false;
        number = number * 10u + digit;
    } while (*p >= '0' && *p <= '9');
    if (*p != ' ') return false;
    *value = number;
    *text = p + 1;
    return true;
}

static bool begin(struct session *s, const char *p)
{
    if (!s->slot || p[0] != s->slot || p[1] != ' ') return false;
    p += 2;
    uint32_t size, crc = 0;
    if (!decimal_field(&p, &size) || size < MIN_IMAGE_SIZE || size > SLOT_CAPACITY) return false;
    for (unsigned i = 0; i < 8; ++i) {
        int nibble = hex_digit(*p++);
        if (nibble < 0) return false;
        crc = (crc << 4) | (unsigned)nibble;
    }
    if (*p || !upload_begin(s->slot)) return false;
    s->offset = 0;
    s->length = size;
    s->crc = crc;
    s->active = true;
    return true;
}

static bool data(struct session *s, const char *p)
{
    uint32_t offset, count = 0;
    uint8_t bytes[128];
    if (!s->active || !decimal_field(&p, &offset) || offset != s->offset) return false;
    while (*p) {
        int hi = hex_digit(*p++);
        if (hi < 0 || !*p || count == sizeof bytes) return false;
        int lo = hex_digit(*p++);
        if (lo < 0) return false;
        bytes[count++] = (uint8_t)((hi << 4) | lo);
    }
    if (!count || count > s->length - offset) return false;
    if ((count & 3u) && count != s->length - offset) return false;
    if (!upload_write(s->slot, offset, bytes, count)) return false;
    s->offset += count;
    return true;
}

const char *protocol_line(struct session *s, const char *line)
{
    if (!strcmp(line, "HELLO")) {
        *s = (struct session){.slot = upload_target()};
        return s->slot == 'A' ? "READY A\n" : "READY B\n";
    }
    if (!strncmp(line, "BEGIN ", 6) && begin(s, line + 6)) return "OK\n";
    if (!strncmp(line, "DATA ", 5) && data(s, line + 5)) return "OK\n";
    if (!strcmp(line, "END") && s->active && s->length == s->offset &&
        upload_end(s->slot, s->length, s->crc)) {
        *s = (struct session){0};
        return "STAGED\n";
    }
    *s = (struct session){0};
    return "ERR\n";
}
