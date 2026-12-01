/* Native integration peer. Production command parser + vector/CRC code, RAM flash.
 * argv[1] selects the writable slot. No MCU timing, reset, or flash emulation. */
#include "protocol.h"
#include "journal.h"
#include <stdio.h>
#include <string.h>

static char target;
static uint8_t image[SLOT_CAPACITY];

char upload_target(void) { return target; }

bool upload_begin(char slot)
{
    if (slot != target) return false;
    memset(image, 0xff, sizeof image);
    return true;
}

bool upload_write(char slot, uint32_t offset, const uint8_t *data, uint32_t size)
{
    if (slot != target || offset > sizeof image || size > sizeof image - offset) return false;
    for (uint32_t i = 0; i < size; ++i) {
        if ((image[offset+i] & data[i]) != data[i]) return false;
        image[offset+i] = data[i];
    }
    return true;
}

static uint32_t read_word(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

bool upload_end(char slot, uint32_t size, uint32_t expected_crc)
{
    if (slot != target || size < 8 || size > sizeof image) return false;
    enum slot n = slot == 'A' ? SLOT_A : SLOT_B;
    if (!vector_valid(n, size, read_word(image), read_word(image + 4))) return false;
    uint32_t crc = UINT32_MAX;
    for (uint32_t i = 0; i < size; i += 4) crc = crc_word(crc, read_word(image + i));
    return crc == expected_crc;
}

int main(int argc, char **argv)
{
    if ((argc != 2 && argc != 3) || (strcmp(argv[1], "A") && strcmp(argv[1], "B"))) return 2;
    bool wait_for_reset = argc == 3 && !strcmp(argv[2], "reset-after-first-probe");
    target = argv[1][0];
    struct session session = {0};
    char line[512];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        /* On a provisioned board the first probe can reach the application
         * before the operator taps RESET. The next HELLO reaches recovery. */
        if (wait_for_reset) {
            if (fputs("unknown command\n", stdout) == EOF || fflush(stdout) == EOF) return 1;
            wait_for_reset = false;
            continue;
        }
        const char *reply = protocol_line(&session, line);
        if (fputs(reply, stdout) == EOF || fflush(stdout) == EOF) return 1;
        if (!strcmp(reply, "STAGED\n")) break;  /* Board resets here. */
    }
    return 0;
}
