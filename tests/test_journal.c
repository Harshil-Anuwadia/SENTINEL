#include "journal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Model two independently erasable sectors. Every program can leave a prefix
 * of successful words and one torn word. Cut schedules use only 1->0 writes. */
static uint32_t memory[2][PAGE_WORDS], baseline[2][PAGE_WORDS];
static int until_failure = -1;
static uint32_t partial_bits;
static int erase_words = -1;
static bool erase_backwards;
static unsigned cuts;
static const struct image_info image_a = {SLOT_A, 4096, 0x01234567};
static const struct image_info image_b = {SLOT_B, 5017, 0x89abcdef};

static bool erase(unsigned page)
{
    if (erase_words < 0) {
        memset(memory[page], 0xff, sizeof memory[page]);
        return true;
    }
    for (int i = 0; i < erase_words; ++i) {
        unsigned index = erase_backwards ? PAGE_WORDS - 1u - (unsigned)i : (unsigned)i;
        memory[page][index] = UINT32_MAX;
    }
    return false;
}

static bool program(unsigned page, unsigned index, uint32_t value)
{
    assert(memory[page][index] == UINT32_MAX);
    if (until_failure == 0) {
        memory[page][index] &= value | partial_bits;
        return false;
    }
    if (until_failure > 0) --until_failure;
    memory[page][index] = value;
    return true;
}

static const struct journal j = {{memory[0], memory[1]}, erase, program};

static struct boot_state load(void)
{
    struct boot_state s;
    journal_load(&j, &s);
    return s;
}

static bool same_image(struct image_info a, struct image_info b)
{
    return a.slot == b.slot && a.size == b.size && a.crc == b.crc;
}

static bool same_state(struct boot_state a, struct boot_state b)
{
    return a.phase == b.phase && same_image(a.good, b.good) &&
           same_image(a.candidate, b.candidate);
}

static void verify_cuts(struct boot_state desired, unsigned reserve, bool allow_erase)
{
    const struct boot_state previous = load();
    const uint32_t masks[] = {UINT32_MAX, 0xaaaaaaaa, 0x55555555, 0};
    memcpy(baseline, memory, sizeof memory);
    for (unsigned cut = 0; cut < RECORD_WORDS; ++cut) {
        for (unsigned m = 0; m < sizeof masks / sizeof masks[0]; ++m) {
            memcpy(memory, baseline, sizeof memory);
            until_failure = (int)cut;
            partial_bits = masks[m];
            assert(!journal_store(&j, &desired, reserve, allow_erase));
            struct boot_state found = load();
            bool full_commit = cut == RECORD_WORDS - 1 && partial_bits == 0;
            assert(same_state(found, full_commit ? desired : previous));
            ++cuts;
        }
    }
    until_failure = -1;
    memcpy(memory, baseline, sizeof memory);
    assert(journal_store(&j, &desired, reserve, allow_erase));
    assert(same_state(load(), desired));
}

static void vector_tests(void)
{
    uint32_t pc = SLOT_A_BASE + VECTOR_BYTES + 1;
    assert(vector_valid(SLOT_A, MIN_IMAGE_SIZE, 0x20020000, pc));
    assert(!vector_valid(SLOT_B, 2048, 0x20020000, pc));
    assert(!vector_valid(SLOT_A, MIN_IMAGE_SIZE - 1, 0x20020000, pc));
    assert(!vector_valid(SLOT_A, SLOT_CAPACITY + 1, 0x20020000, pc));
    assert(!vector_valid(SLOT_A, 1024, 0x20000200, pc));
    assert(!vector_valid(SLOT_A, 1024, 0x20020008, pc));
    assert(!vector_valid(SLOT_A, 1024, 0x20000204, pc));
    assert(!vector_valid(SLOT_A, 1024, 0x20020000, pc - 1));
    assert(!vector_valid(SLOT_A, 1024, 0x20020000, pc - 2));
    assert(!vector_valid(SLOT_A, 1024, 0x20020000, SLOT_A_BASE + 1025));
    assert(!vector_valid(SLOT_A, 1024, 0x20020000, UINT32_MAX));
    assert(crc_word(UINT32_MAX, 0x12345678) == UINT32_C(0xdf8a8a2b));
}

static void transitions(void)
{
    memset(memory, 0xff, sizeof memory);
    struct boot_state state = load();
    assert(writable_slot(&state) == SLOT_A);
    assert(select_boot(&state, false, false) == NO_SLOT);
    assert(!stage_image(&state, image_b));
    assert(stage_image(&state, image_a));
    verify_cuts(state, 2, true);
    assert(select_boot(&state, false, true) == SLOT_A);
    assert(arm_trial(&state));
    verify_cuts(state, 1, true);
    /* Reset before first-ever confirmation leaves only serial recovery. */
    assert(select_boot(&state, false, true) == NO_SLOT);
    assert(!confirm_slot(&state, SLOT_B));
    assert(confirm_slot(&state, SLOT_A));
    verify_cuts(state, 0, false);
    assert(writable_slot(&state) == SLOT_B);
    assert(!stage_image(&state, image_a));
    assert(stage_image(&state, image_b));
    verify_cuts(state, 2, true);
    assert(select_boot(&state, true, false) == SLOT_A);
    assert(select_boot(&state, false, true) == SLOT_B);
    assert(arm_trial(&state));
    verify_cuts(state, 1, true);
    /* A watchdog, pin reset, or power cut after arm consumes the only try. */
    assert(select_boot(&state, true, true) == SLOT_A);
    assert(select_boot(&state, false, true) == NO_SLOT);
    assert(!confirm_slot(&state, SLOT_A));
    struct boot_state stable = state;
    discard_candidate(&stable);
    verify_cuts(stable, 0, true); /* beginning a replacement retires old trial */
    assert(stage_image(&stable, image_b));
    assert(journal_store(&j, &stable, 2, true));
    assert(arm_trial(&stable));
    assert(journal_store(&j, &stable, 1, true));
    assert(confirm_slot(&stable, SLOT_B));
    verify_cuts(stable, 0, false);
    assert(select_boot(&stable, true, false) == SLOT_B);
}

static void rotation(void)
{
    memset(memory, 0xff, sizeof memory);
    struct boot_state a = empty_state();
    a.good = image_a;
    assert(journal_store(&j, &a, 0, true));
    /* Non-erased garbage after record zero simulates consumed/torn space. */
    memset(memory[0] + RECORD_WORDS, 0, sizeof memory[0] - 4 * RECORD_WORDS);
    assert(journal_store(&j, &a, 0, true));
    memset(memory[1] + RECORD_WORDS, 0, sizeof memory[1] - 4 * RECORD_WORDS);
    struct boot_state b = a;
    assert(stage_image(&b, image_b));
    assert(!journal_store(&j, &b, 2, false));
    memcpy(baseline, memory, sizeof memory);
    for (unsigned direction = 0; direction < 2; ++direction) {
        erase_backwards = direction != 0;
        for (erase_words = 0; erase_words <= (int)PAGE_WORDS; ++erase_words) {
            memcpy(memory, baseline, sizeof memory);
            assert(!journal_store(&j, &b, 2, true));
            struct boot_state found = load();
            assert(same_state(found, a) && found.sequence == 2);
            ++cuts;
        }
    }
    erase_words = -1;
    memcpy(memory, baseline, sizeof memory);
    verify_cuts(b, 2, true);
    assert(arm_trial(&b));
    assert(journal_store(&j, &b, 1, false));
    assert(confirm_slot(&b, SLOT_B));
    assert(journal_store(&j, &b, 0, false));
}

static void reject_wide_fields(void)
{
    memset(memory, 0xff, sizeof memory);
    struct boot_state s = empty_state();
    s.good = image_a;
    assert(journal_store(&j, &s, 0, true));
    const unsigned fields[] = {2, 3, 6};
    for (unsigned i = 0; i < sizeof fields / sizeof fields[0]; ++i) {
        uint32_t *value = &memory[0][fields[i]];
        *value += 256u;
        uint32_t crc = UINT32_MAX;
        for (unsigned word = 0; word < 14; ++word) crc = crc_word(crc, memory[0][word]);
        memory[0][14] = crc;
        assert(load().good.slot == NO_SLOT);
        *value -= 256u;
    }
}

static void corrupt_and_wrap(void)
{
    memset(memory, 0xff, sizeof memory);
    struct boot_state s = empty_state();
    s.good = image_a;
    assert(journal_store(&j, &s, 0, true));
    memory[0][1] = UINT32_MAX;
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < 14; ++i) crc = crc_word(crc, memory[0][i]);
    memory[0][14] = crc;
    assert(stage_image(&s, image_b));
    assert(journal_store(&j, &s, 2, true));
    assert(load().sequence == 0 && load().phase == STAGED);
    memory[0][RECORD_WORDS + 5] ^= 1u;
    assert(load().sequence == UINT32_MAX && load().phase == STABLE);
    memory[0][15] ^= 1u;
    assert(load().good.slot == NO_SLOT);
}

int main(void)
{
    vector_tests();
    transitions();
    rotation();
    corrupt_and_wrap();
    reject_wide_fields();
    printf("PASS: journal/policy/vector/CRC tests; %u simulated interrupted stores/erases.\n", cuts);
    return 0;
}
