#include "flash.h"
#include "stm32f446xx.h"

#define META0 UINT32_C(0x08008000)
#define META1 UINT32_C(0x0800c000)
#define ERRORS (FLASH_SR_SOP | FLASH_SR_RDERR | FLASH_SR_WRPERR | FLASH_SR_PGAERR | FLASH_SR_PGPERR | FLASH_SR_PGSERR)
/* PSIZE=10 is word parallelism. Board supply must stay at 2.7–3.6 V for writes. */
#define WORD_PSIZE (2u << 8)

static void wait_ready(void)
{
    while (FLASH->SR & FLASH_SR_BSY) {}
}

static bool unlock(void)
{
    wait_ready();
    if (FLASH->CR & FLASH_CR_LOCK) {
        FLASH->KEYR = UINT32_C(0x45670123);
        FLASH->KEYR = UINT32_C(0xcdef89ab);
    }
    FLASH->SR = ERRORS | FLASH_SR_EOP;
    return !(FLASH->CR & FLASH_CR_LOCK);
}

static bool finish(void)
{
    __DSB();
    wait_ready();
    bool ok = !(FLASH->SR & ERRORS);
    FLASH->CR = FLASH_CR_LOCK;
    return ok;
}

static bool erase_sector(unsigned number)
{
    if (!unlock()) return false;
    FLASH->CR = WORD_PSIZE | FLASH_CR_SER | (number << 3);
    FLASH->CR |= FLASH_CR_STRT;
    bool ok = finish();
    uint32_t saved = FLASH->ACR;
    uint32_t disabled = saved & ~(FLASH_ACR_DCEN | FLASH_ACR_ICEN);
    FLASH->ACR = disabled;
    FLASH->ACR = disabled | FLASH_ACR_DCRST | FLASH_ACR_ICRST;
    FLASH->ACR = disabled;
    FLASH->ACR = saved;
    __DSB();
    __ISB();
    return ok;
}

static bool program(uint32_t address, uint32_t value)
{
    volatile uint32_t *word = (volatile uint32_t *)(uintptr_t)address;
    if (*word != UINT32_MAX) return false;
    if (value == UINT32_MAX) return true;
    if (!unlock()) return false;
    FLASH->CR = WORD_PSIZE | FLASH_CR_PG;
    *word = value;
    return finish() && *word == value;
}

static bool erase_meta(unsigned page)
{
    return page < 2 && erase_sector(page + 2);
}

static bool write_meta(unsigned page, unsigned index, uint32_t value)
{
    if (page > 1 || index >= PAGE_WORDS) return false;
    return program((page ? META1 : META0) + 4u * index, value);
}

const struct journal flash_journal = {
    {(const volatile uint32_t *)META0, (const volatile uint32_t *)META1},
    erase_meta, write_meta
};

bool slot_erase(enum slot slot)
{
    return slot_base(slot) && erase_sector(slot == SLOT_A ? 5 : 6);
}

bool slot_write(enum slot slot, uint32_t offset, const uint8_t *data, uint32_t count)
{
    uint32_t base = slot_base(slot);
    if (!base || (offset & 3u) || offset > SLOT_CAPACITY ||
        !count || count > SLOT_CAPACITY - offset) return false;
    for (uint32_t i = 0; i < count; i += 4u) {
        uint32_t value = UINT32_MAX;
        for (unsigned k = 0; k < 4 && i + k < count; ++k) {
            uint32_t shift = k * 8u;
            value = (value & ~(UINT32_C(0xff) << shift)) | ((uint32_t)data[i+k] << shift);
        }
        if (!program(base + offset + i, value)) return false;
    }
    return true;
}

bool image_valid(struct image_info image)
{
    uint32_t base = slot_base(image.slot);
    if (!base || image.size < MIN_IMAGE_SIZE || image.size > SLOT_CAPACITY) return false;
    const volatile uint32_t *words = (const volatile uint32_t *)(uintptr_t)base;
    if (!vector_valid(image.slot, image.size, words[0], words[1])) return false;
    RCC->AHB1ENR |= RCC_AHB1ENR_CRCEN;
    (void)RCC->AHB1ENR;
    CRC->CR = CRC_CR_RESET;
    /* The final flash word's unused byte lanes were programmed to 0xff. */
    for (uint32_t i = 0; i < (image.size + 3u) / 4u; ++i) CRC->DR = words[i];
    return CRC->DR == image.crc;
}
