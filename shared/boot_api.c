#include "boot_api.h"
#include "flash.h"
#include "stm32f446xx.h"

/* Called by the health task alone, after proving live acquisition. */
bool boot_confirm_running(void)
{
    enum slot running;
    if (SCB->VTOR == SLOT_A_BASE) running = SLOT_A;
    else if (SCB->VTOR == SLOT_B_BASE) running = SLOT_B;
    else return false;

    struct boot_state state;
    journal_load(&flash_journal, &state);
    if (state.good.slot == running) return true;
    if (!confirm_slot(&state, running)) return false;
    /* Stage/arm reserved this record. Never erase from the running application. */
    return journal_store(&flash_journal, &state, 0, false);
}

void watchdog_feed(void)
{
    IWDG->KR = 0xaaaau;
}
