.syntax unified
.cpu cortex-m4
.thumb

/* RM0390 interrupt vector table. Reserved entries are zero. The default
 * handler covers implemented device interrupts which this firmware never enables. */
.section .isr_vector,"a",%progbits
.balign 512
.global vectors
vectors:
    .word _estack, Reset_Handler, Default_Handler, HardFault_Handler
    .word Default_Handler, Default_Handler, Default_Handler, 0, 0, 0, 0
    .word SVC_Handler, Default_Handler, 0, PendSV_Handler, SysTick_Handler
    .set irq, 0
    .rept 97
        .if irq == 38
            .word USART2_IRQHandler
        .elseif irq == 56
            .word DMA2_Stream0_IRQHandler
        .elseif irq == 61 || irq == 62 || irq == 79 || irq == 80 || irq == 82 || irq == 83 || irq == 85 || irq == 86 || irq == 88 || irq == 89 || irq == 90
            .word 0
        .else
            .word Default_Handler
        .endif
        .set irq, irq + 1
    .endr

.section .text.Reset_Handler,"ax",%progbits
.thumb_func
.global Reset_Handler
Reset_Handler:
    cpsid i
    /* Own vector table even after a debugger launch. Boot handover is from
     * privileged thread mode, with peripheral IRQs already disabled. */
    ldr r0, =0xe000ed08
    ldr r1, =vectors
    str r1, [r0]
    dsb
    isb
    ldr r0, =0xe000ed88        /* CP10/CP11 for the GCC Cortex-M4F ABI. */
    ldr r1, [r0]
    orr r1, r1, #(0xf << 20)
    str r1, [r0]
    dsb
    isb
    ldr r0, =_sidata
    ldr r1, =_sdata
    ldr r2, =_edata
1:  cmp r1, r2
    bhs 2f
    ldr r3, [r0], #4
    str r3, [r1], #4
    b 1b
2:  ldr r1, =_sbss
    ldr r2, =_ebss
    movs r3, #0
3:  cmp r1, r2
    bhs 4f
    str r3, [r1], #4
    b 3b
4:  cpsie i
    bl main
    b Default_Handler

.section .text.Default_Handler,"ax",%progbits
.thumb_func
.global Default_Handler
Default_Handler:
    cpsid i
    b .

.macro weak_default name
    .weak \name
    .thumb_set \name, Default_Handler
.endm
weak_default SVC_Handler
weak_default PendSV_Handler
weak_default SysTick_Handler
weak_default USART2_IRQHandler
weak_default DMA2_Stream0_IRQHandler

.section .text.HardFault_Handler,"ax",%progbits
.thumb_func
.global HardFault_Handler
HardFault_Handler:
    cpsid i
    tst lr, #4
    ite eq
    mrseq r0, msp
    mrsne r0, psp
    ldr r2, =_fault_stack_top
    msr msp, r2
    b fault_capture
.section .note.GNU-stack,"",%progbits
