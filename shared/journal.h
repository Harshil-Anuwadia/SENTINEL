#ifndef SENTINEL_JOURNAL_H
#define SENTINEL_JOURNAL_H

#include <stdbool.h>
#include <stdint.h>

#define SLOT_A_BASE UINT32_C(0x08020000)
#define SLOT_B_BASE UINT32_C(0x08040000)
#define SLOT_CAPACITY UINT32_C(0x20000)
#define VECTOR_BYTES (113u * 4u)
#define MIN_IMAGE_SIZE (VECTOR_BYTES + 2u)
#define PAGE_WORDS 4096u
#define RECORD_WORDS 16u
#define RECORD_COUNT (PAGE_WORDS / RECORD_WORDS)

enum slot { SLOT_A, SLOT_B, NO_SLOT };
enum phase { STABLE, STAGED, ATTEMPTED };
struct image_info {
    enum slot slot;
    uint32_t size, crc;
};
struct boot_state {
    uint32_t sequence;
    enum phase phase;
    struct image_info good, candidate;
};
struct journal {
    const volatile uint32_t *page[2];
    bool (*erase)(unsigned page);
    bool (*program)(unsigned page, unsigned word, uint32_t value);
};
struct position {
    int page;
    unsigned record;
};

uint32_t crc_word(uint32_t crc, uint32_t word);
uint32_t slot_base(enum slot slot);
bool vector_valid(enum slot slot, uint32_t length, uint32_t sp, uint32_t reset);
struct boot_state empty_state(void);
enum slot writable_slot(const struct boot_state *state);
enum slot select_boot(const struct boot_state *state, bool good_valid, bool candidate_valid);
void discard_candidate(struct boot_state *state);
bool stage_image(struct boot_state *state, struct image_info image);
bool arm_trial(struct boot_state *state);
bool confirm_slot(struct boot_state *state, enum slot running);

struct position journal_load(const struct journal *j, struct boot_state *state);
/* Keep reserve erased records after this one for subsequent state transitions. */
bool journal_store(const struct journal *j, const struct boot_state *state,
                   unsigned reserve, bool can_erase);
#endif
