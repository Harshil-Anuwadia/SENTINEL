#include "journal.h"

#define MAGIC UINT32_C(0x534a4e31) /* SJN1, fixed format, little-endian words */
#define COMMIT UINT32_C(0xb007c0de)
#define CHECKSUM_WORD 14u
#define COMMIT_WORD 15u

uint32_t crc_word(uint32_t crc, uint32_t word)
{
    crc ^= word;
    for (unsigned bit = 0; bit < 32; ++bit) {
        crc = (crc << 1) ^ ((crc >> 31) ? UINT32_C(0x04c11db7) : 0u);
    }
    return crc;
}

uint32_t slot_base(enum slot slot)
{
    if (slot == SLOT_A) return SLOT_A_BASE;
    if (slot == SLOT_B) return SLOT_B_BASE;
    return 0;
}

bool vector_valid(enum slot slot, uint32_t length, uint32_t sp, uint32_t reset)
{
    uint32_t base = slot_base(slot);
    uint32_t pc = reset & ~UINT32_C(1);
    return base && length >= MIN_IMAGE_SIZE && length <= SLOT_CAPACITY &&
           !(sp & 7u) && sp > UINT32_C(0x20000200) && sp <= UINT32_C(0x20020000) &&
           (reset & 1u) && pc >= base + VECTOR_BYTES && pc + 2u >= pc &&
           pc + 2u <= base + length;
}

struct boot_state empty_state(void)
{
    return (struct boot_state){.phase = STABLE, .good.slot = NO_SLOT, .candidate.slot = NO_SLOT};
}

enum slot writable_slot(const struct boot_state *state)
{
    return state->good.slot == SLOT_A ? SLOT_B : SLOT_A;
}

enum slot select_boot(const struct boot_state *s, bool good_valid, bool candidate_valid)
{
    if (s->phase == STAGED && candidate_valid) return s->candidate.slot;
    if (good_valid) return s->good.slot;
    return NO_SLOT;
}

void discard_candidate(struct boot_state *state)
{
    state->candidate = (struct image_info){.slot = NO_SLOT};
    state->phase = STABLE;
}

static bool image_present(struct image_info image)
{
    return slot_base(image.slot) && image.size >= MIN_IMAGE_SIZE && image.size <= SLOT_CAPACITY;
}

bool stage_image(struct boot_state *state, struct image_info image)
{
    if (!image_present(image) || image.slot != writable_slot(state)) return false;
    state->candidate = image;
    state->phase = STAGED;
    return true;
}

bool arm_trial(struct boot_state *state)
{
    if (state->phase != STAGED) return false;
    state->phase = ATTEMPTED;
    return true;
}

bool confirm_slot(struct boot_state *state, enum slot running)
{
    if (running == NO_SLOT || state->phase != ATTEMPTED || state->candidate.slot != running)
        return false;
    state->good = state->candidate;
    discard_candidate(state);
    return true;
}

static bool state_valid(const struct boot_state *state)
{
    if (state->good.slot != NO_SLOT && !image_present(state->good)) return false;
    if (state->phase == STABLE) return state->candidate.slot == NO_SLOT;
    return (state->phase == STAGED || state->phase == ATTEMPTED) &&
           image_present(state->candidate) && state->candidate.slot == writable_slot(state);
}

static uint32_t checksum(const volatile uint32_t *words)
{
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < CHECKSUM_WORD; ++i) crc = crc_word(crc, words[i]);
    return crc;
}

static bool decode(const volatile uint32_t *words, struct boot_state *state)
{
    if (words[COMMIT_WORD] != COMMIT || words[0] != MAGIC ||
        words[CHECKSUM_WORD] != checksum(words)) return false;
    /* On Arm enum storage may be narrower than a flash word. Validate full
     * on-flash encodings before converting them to in-memory enum types. */
    if (words[2] > ATTEMPTED || words[3] > NO_SLOT || words[6] > NO_SLOT)
        return false;
    *state = (struct boot_state){
        .sequence = words[1], .phase = words[2],
        .good = {words[3], words[4], words[5]},
        .candidate = {words[6], words[7], words[8]}
    };
    return state_valid(state);
}

struct position journal_load(const struct journal *j, struct boot_state *state)
{
    struct position latest = {-1, 0};
    *state = empty_state();
    for (unsigned page = 0; page < 2; ++page) {
        for (unsigned record = 0; record < RECORD_COUNT; ++record) {
            struct boot_state next;
            if (!decode(&j->page[page][record * RECORD_WORDS], &next)) continue;
            uint32_t difference = next.sequence - state->sequence;
            if (latest.page < 0 || (difference && difference < UINT32_C(0x80000000))) {
                latest = (struct position){(int)page, record};
                *state = next;
            }
        }
    }
    return latest;
}

static bool erased(const struct journal *j, unsigned page, unsigned record)
{
    const volatile uint32_t *words = j->page[page] + record * RECORD_WORDS;
    for (unsigned i = 0; i < RECORD_WORDS; ++i) {
        if (words[i] != UINT32_MAX) return false;
    }
    return true;
}

static unsigned free_run(const struct journal *j, unsigned page, unsigned start, unsigned reserve)
{
    unsigned run = 0;
    for (unsigned record = start; record < RECORD_COUNT; ++record) {
        run = erased(j, page, record) ? run + 1 : 0;
        if (run == reserve + 1) return record - reserve;
    }
    return RECORD_COUNT;
}

bool journal_store(const struct journal *j, const struct boot_state *s,
                   unsigned reserve, bool can_erase)
{
    if (!state_valid(s) || reserve >= RECORD_COUNT) return false;
    struct boot_state old;
    struct position pos = journal_load(j, &old);
    unsigned page = pos.page < 0 ? 0u : (unsigned)pos.page;
    unsigned start = pos.page < 0 ? 0u : pos.record + 1;
    unsigned record = free_run(j, page, start, reserve);
    if (record == RECORD_COUNT) {
        page ^= 1u;
        if (!can_erase || !j->erase(page)) return false;
        record = 0;
    }
    uint32_t words[RECORD_WORDS] = {
        MAGIC, old.sequence + 1u, s->phase, s->good.slot, s->good.size, s->good.crc,
        s->candidate.slot, s->candidate.size, s->candidate.crc
    };
    words[CHECKSUM_WORD] = checksum(words);
    words[COMMIT_WORD] = COMMIT;
    for (unsigned i = 0; i < RECORD_WORDS; ++i) {
        if (!j->program(page, record * RECORD_WORDS + i, words[i]) ||
            j->page[page][record * RECORD_WORDS + i] != words[i]) return false;
    }
    return true;
}
