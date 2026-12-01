#include "protocol.h"
#include "flash.h"
#include "boot_api.h"
#include "stm32f446xx.h"
#include <string.h>

#define HSI_HZ UINT32_C(16000000)
#define OPEN_WINDOW (HSI_HZ * 3u / 2u)
#define SESSION_TIMEOUT (HSI_HZ * 15u)

static struct boot_state state;

static enum slot from_letter(char slot)
{
    if (slot == 'A') return SLOT_A;
    if (slot == 'B') return SLOT_B;
    return NO_SLOT;
}

char upload_target(void)
{
    return writable_slot(&state) == SLOT_A ? 'A' : 'B';
}

bool upload_begin(char letter)
{
    enum slot slot = from_letter(letter);
    if (slot != writable_slot(&state)) return false;
    /* Retire any earlier queued image before changing its bytes. */
    if (state.phase != STABLE) {
        struct boot_state stable = state;
        discard_candidate(&stable);
        if (!journal_store(&flash_journal, &stable, 0, true)) return false;
        state = stable;
    }
    return slot_erase(slot);
}

bool upload_write(char letter, uint32_t offset, const uint8_t *bytes, uint32_t size)
{
    enum slot slot = from_letter(letter);
    return slot == writable_slot(&state) && slot_write(slot, offset, bytes, size);
}

bool upload_end(char letter, uint32_t size, uint32_t crc)
{
    struct image_info image = {from_letter(letter), size, crc};
    struct boot_state next = state;
    if (!image_valid(image) || !stage_image(&next, image)) return false;
    if (!journal_store(&flash_journal, &next, 2, true)) return false;
    state = next;
    return true;
}

static void uart_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
    (void)RCC->AHB1ENR;
    GPIOA->AFR[0] = (GPIOA->AFR[0] & ~(0xffu << 8)) | (0x77u << 8);
    GPIOA->MODER = (GPIOA->MODER & ~(15u << 4)) | (10u << 4);
    GPIOA->PUPDR = (GPIOA->PUPDR & ~(3u << 6)) | (1u << 6);
    RCC->APB1ENR |= RCC_APB1ENR_USART2EN;
    (void)RCC->APB1ENR;
    USART2->BRR = (HSI_HZ + 57600u) / 115200u;
    USART2->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_UE;
}

static void reply(const char *text)
{
    while (*text) {
        while (!(USART2->SR & USART_SR_TXE)) {}
        USART2->DR = (uint8_t)*text++;
    }
}

/* No interrupt, scheduler or stack access between replacing MSP and branch. */
__attribute__((naked,noreturn)) static void branch_to_reset(
    uint32_t sp __attribute__((unused)), uint32_t reset __attribute__((unused)))
{
    __asm volatile(
        "movs r2, #0\n"
        "msr control, r2\n"
        "msr basepri, r2\n"
        "msr faultmask, r2\n"
        "isb\n"
        "msr msp, r0\n"
        "bx r1\n");
}

__attribute__((noreturn)) static void launch(enum slot slot)
{
    const uint32_t base = slot_base(slot);
    const volatile uint32_t *vectors = (const volatile uint32_t *)(uintptr_t)base;
    __disable_irq();
    SysTick->CTRL = 0;
    SysTick->LOAD = 0;
    SysTick->VAL = 0;
    for (unsigned i = 0; i < (SCnSCB->ICTR & 15u) + 1u; ++i) {
        NVIC->ICER[i] = UINT32_MAX;
        NVIC->ICPR[i] = UINT32_MAX;
    }
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
    RCC->APB1RSTR |= RCC_APB1RSTR_USART2RST;
    RCC->APB1RSTR &= ~RCC_APB1RSTR_USART2RST;
    RCC->AHB1RSTR |= RCC_AHB1RSTR_GPIOARST | RCC_AHB1RSTR_CRCRST;
    RCC->AHB1RSTR &= ~(RCC_AHB1RSTR_GPIOARST | RCC_AHB1RSTR_CRCRST);
    RCC->APB1ENR &= ~RCC_APB1ENR_USART2EN;
    RCC->AHB1ENR &= ~(RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_CRCEN);
    DWT->CTRL &= ~DWT_CTRL_CYCCNTENA_Msk;
    DWT->CYCCNT = 0;
    IWDG->KR = 0xccccu;
    IWDG->KR = 0x5555u;
    IWDG->PR = 4u;       /* divide LSI by 64 */
    IWDG->RLR = 1499u;
    while (IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) {}
    watchdog_feed();
    SCB->VTOR = base;
    __DSB();
    __ISB();
    branch_to_reset(vectors[0], vectors[1]);
}

static void try_boot(void)
{
    bool good = image_valid(state.good);
    bool staged = state.phase == STAGED && image_valid(state.candidate);
    enum slot next = select_boot(&state, good, staged);
    if (next == NO_SLOT) return;
    if (next == state.candidate.slot) {
        struct boot_state attempted = state;
        if (!arm_trial(&attempted) || !journal_store(&flash_journal, &attempted, 1, true)) {
            /* Never execute a candidate if consuming its attempt failed. */
            if (good) launch(state.good.slot);
            return;
        }
    }
    launch(next);
}

int main(void)
{
    uart_init();
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    journal_load(&flash_journal, &state);

    struct session session = {0};
    uint32_t last = DWT->CYCCNT;
    bool connected = false, recovery = false, damaged = false;
    char line[288];
    unsigned used = 0;
    for (;;) {
        uint32_t elapsed = DWT->CYCCNT - last;
        if (connected && elapsed >= SESSION_TIMEOUT) NVIC_SystemReset();
        if (!connected && !recovery && elapsed >= OPEN_WINDOW) {
            try_boot();
            recovery = true;
        }
        uint32_t sr = USART2->SR;
        if (!(sr & (USART_SR_RXNE | USART_SR_ORE))) continue;
        char ch = (char)USART2->DR;
        if (sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) damaged = true;
        if (ch != '\n') {
            if (used >= sizeof line - 1u || ch == 0) damaged = true;
            else line[used++] = ch;
            continue;
        }
        if (used && line[used-1] == '\r') --used;
        line[used] = 0;
        if (!damaged && !strcmp(line, "HELLO")) connected = true;
        if (connected) {
            const char *answer = protocol_line(&session, damaged ? "" : line);
            reply(answer);
            last = DWT->CYCCNT;
            if (!strcmp(answer, "STAGED\n")) {
                while (!(USART2->SR & USART_SR_TC)) {}
                NVIC_SystemReset();
            }
        }
        used = 0;
        damaged = false;
    }
}
