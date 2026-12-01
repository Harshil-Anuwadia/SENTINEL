ENTRY(Reset_Handler)
MEMORY {
    FLASH (rx) : ORIGIN = FLASH_BASE, LENGTH = FLASH_SIZE
    RETAIN (rw) : ORIGIN = 0x20000000, LENGTH = 512
    RAM (rwx) : ORIGIN = 0x20000200, LENGTH = 128K - 512
}
_estack = ORIGIN(RAM) + LENGTH(RAM);
_fault_stack_top = ORIGIN(RETAIN) + LENGTH(RETAIN);
SECTIONS {
    .isr_vector : { KEEP(*(.isr_vector)) } > FLASH
    .text : { *(.text*) *(.rodata*) . = ALIGN(4); } > FLASH
    .ARM.extab : { *(.ARM.extab*) } > FLASH
    .ARM.exidx : { *(.ARM.exidx*) } > FLASH
    .retained (NOLOAD) : { KEEP(*(.retained)) } > RETAIN
    .data : {
        . = ALIGN(4); _sdata = .;
        *(.data*) *(.ramfunc*) . = ALIGN(4);
        _edata = .;
    } > RAM AT> FLASH
    _sidata = LOADADDR(.data);
    .bss (NOLOAD) : {
        . = ALIGN(8); _sbss = .; *(.bss*) *(COMMON)
        . = ALIGN(8); _ebss = .;
    } > RAM
    /DISCARD/ : { *(.note.GNU-stack) *(.comment) }
    ASSERT(ADDR(.isr_vector) == FLASH_BASE, "Vector table must start at flash base")
    ASSERT(SIZEOF(.isr_vector) == (16 + 97) * 4, "Incomplete F446 vector table")
    ASSERT(SIZEOF(.retained) <= 64, "Leave space for the HardFault emergency stack")
    ASSERT(_ebss + 2048 <= _estack, "Insufficient MSP headroom")
}
