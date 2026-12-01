#include "fault.h"
#include "stm32f446xx.h"

#define FAULT_MAGIC 0x53464C54u
typedef struct {
    uint32_t magic;
    fault_snapshot_t state;
    uint32_t check;
} retained_fault_t;

__attribute__((section(".retained"))) static volatile retained_fault_t last_fault;

/* This is a warm-reset diagnostic with an accidental-corruption check. */
static uint32_t checksum(fault_snapshot_t s)
{
    return FAULT_MAGIC ^ s.pc ^ s.lr ^ s.cfsr ^ s.hfsr;
}

bool fault_read(fault_snapshot_t *out)
{
    if (last_fault.magic != FAULT_MAGIC) return false;
    fault_snapshot_t s = last_fault.state;
    if (last_fault.check != checksum(s)) return false;
    *out = s;
    return true;
}

__attribute__((noreturn)) void fault_capture(const uint32_t *frame)
{
    /* Both basic and extended Cortex-M4F frames start with R0..xPSR.
     * Reject stacking errors and pointers outside regular application RAM. */
    fault_snapshot_t s = { .cfsr = SCB->CFSR, .hfsr = SCB->HFSR };
    uintptr_t addr = (uintptr_t)frame;
    if (!(s.cfsr & (SCB_CFSR_STKERR_Msk | SCB_CFSR_MSTKERR_Msk)) &&
        !(addr & 3u) && addr >= 0x20000200u && addr <= 0x20020000u - 32u) {
        s.lr = frame[5];
        s.pc = frame[6];
    }
    last_fault.magic = 0;
    last_fault.state = s;
    last_fault.check = checksum(s);
    __DMB();
    last_fault.magic = FAULT_MAGIC;
    __DSB();
    NVIC_SystemReset();
}
