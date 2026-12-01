# Telemetry firmware

The application reports the minimum, integer mean and maximum of each completed block from Arduino A0. A potentiometer across 3V3 and GND with its wiper on A0 makes the first readings easy to verify. A0 is PA0 / ADC1_IN0. Use a common ground and keep the signal within the board’s analog supply rails. A floating A0 produces uncontrolled readings. LD2 on PA5 toggles after each healthy supervisor check once the running image has confirmed. [STM32F446xC/E datasheet, pin definitions and ADC characteristics](https://www.st.com/resource/en/datasheet/stm32f446re.pdf) · [NUCLEO-64 board manual UM1724](https://www.st.com/resource/en/user_manual/dm00105823-stm32-nucleo64-boards-mb1136-stmicroelectronics.pdf)

## Clocks and acquisition

| Stage | Configuration | Expected behavior |
|---|---|---|
| Clock tree | Boot handover at HSI nominal 16 MHz, AHB/APB1/APB2 divide by one | Timer, CPU and UART calculations share this assumption. |
| Trigger | TIM2 prescaler 0, ARR 1599, update event on TRGO | Nominal period = 1600 / 16 MHz = 100 µs. Timer starts after ADC and DMA setup. Channel 2 exposes a 50% duty-cycle witness on Arduino A1 (PA1/AF1). |
| ADC | 12-bit right-aligned, channel 0, regular sequence length 1, rising TIM2_TRGO (EXTSEL 6), DDS+DMA, single conversion per trigger | ADCCLK = 8 MHz. One 84-cycle acquisition plus 12 conversion cycles takes about 12 µs. |
| Transfer | DMA2 stream 0 channel 0, peripheral-to-memory, halfwords, memory increment, direct mode, two fixed 64-halfword buffers in SRAM | DMA fills M0 and M1 alternately. Each transfer-complete boundary spans 6.4 ms at the nominal rate. |
| Measurement clock | TIM5 free-runs at nominal 1 MHz, including Sleep | Diagnostics use unsigned differences across counter rollover. Absolute time accuracy follows HSI. |

The DMA mapping is in RM0390 table 29. The ADC regular trigger list, sample-time encodings and timer master-mode selection are in the ADC_CR2, ADC_SMPR2 and TIMx_CR2 descriptions. TIM2's update event during counter initialization occurs with ADC external triggering disabled. A complete timer period separates ADC power-on from its first conversion. [RM0390](https://www.st.com/resource/en/reference_manual/dm00135183-stm32f446xx-advanced-arm-based-32-bit-mcus-stmicroelectronics.pdf)

## Who owns a DMA buffer?

1. Hardware owns the buffer named by the current target bit (CT). The transfer-complete ISR acknowledges the pending flag, reads CT, advances a generation counter and notifies the sensor task.
2. The sensor task captures the generation and CT, checks the hardware flags, and computes into local variables from the **opposite** buffer. It never writes the sample buffers. The task notification is a wakeup, so several pending notifications may coalesce.
3. Before publishing a result, the task rechecks generation, hardware CT and pending transfer-complete/error flags in a short critical section. The checked read must finish within one 6.4 ms buffer period. DMA continues during that section. A transfer completing during or after validation cannot alter previously computed local results. A completed transfer during the actual read makes one or more checks fail.
4. Skipped generations and rejected reads increment `drops`. A repeated ISR target or an interrupt gap above 9.6 ms increments `irq_timing`. A coalesced hardware flag cannot reveal the exact number of physical completions lost. The supervisor latches that timing ambiguity as a fault. A peripheral overrun is detected separately via ADC_SR.OVR.
5. Before confirmation, the supervisor stops triggers, ADC and DMA. It then calls the journal routine and reinitializes acquisition with a new epoch. An in-progress calculation from the old epoch cannot publish. A partial block and pending old work can be discarded by design. `confirm_gaps` counts this interruption. `pause_us` measures the pause/restart routine, while the next published result requires another full block. On an already-confirmed image the journal call performs no programming, but this one planned gap still occurs.

`tests/test_app.c` exercises the shared validity, timing and health predicates. Actual bus ordering, NVIC latency and ADC hardware behavior need board measurements.

## Scheduling and watchdog gate

| Context | Priority | Work and evidence |
|---|---|---|
| DMA2 stream 0 ISR | NVIC 6 | Reads flags and CT, records IRQ timing, calls vTaskNotifyGiveFromISR. |
| USART2 ISR | NVIC 7 | Handles RX/error flags and TX-empty service. Received tokens go into a static queue via xQueueSendFromISR. |
| Supervisor | FreeRTOS 4 | Wakes every 100 ms, checks two independent progress counters, latched faults and ADC overrun. |
| Sensor | FreeRTOS 3 | Blocks on a direct notification, computes and validates block statistics. |
| CLI | FreeRTOS 2 | Waits up to 25 ms for each input character and advances a heartbeat even with an idle console. |
| Idle | FreeRTOS 0 | Sleeps in WFI. TIM5 counts elapsed sleep to estimate awake time. |

The Cortex-M4 implements four NVIC priority bits. PRIGROUP gives all four to preemption. The system-call ceiling uses shifted value 0x50 (logical 5), so both application ISRs can call FromISR routines. PendSV and SysTick use 0xF0. Task priority numbers increase with urgency. The Cortex-M port enables assertions that check ISR priorities in API calls. Static task stacks, queue storage and kernel control blocks avoid heap allocation. Stack overflow checking is enabled. [FreeRTOS Cortex-M priority guidance](https://www.freertos.org/Documentation/02-Kernel/03-Supported-devices/04-Demos/ARM-Cortex/RTOS-Cortex-M3-M4) · [FreeRTOS ISR notification API](https://www.freertos.org/Documentation/02-Kernel/04-API-references/05-Direct-to-task-notifications/02-vTaskNotifyGiveFromISR)

A healthy window requires at least eight new valid blocks, a CLI heartbeat change and no latched sensor or timing fault. Approximately 15–16 blocks should finish per 100 ms under the nominal clock. Three consecutive healthy windows trigger confirmation, ordinarily around 300 ms after scheduling starts. **Only the supervisor feeds the inherited IWDG, and the first feed follows successful confirmation.** Flash stalls or a stopped scheduler can therefore cause recovery. A failed health check latches until reset. After confirmation a watchdog reset reboots that same confirmed image. The separate failing-B build always raises the injected-fault flag before confirmation, exercising trial rollback. No application code depends on a precise three-second IWDG interval.

## CLI reference

Open the ST-LINK virtual COM port at 115200 baud, 8 data bits, no parity, one stop bit, flow control off. Send a command followed by CR or LF. Input lines are bounded at 39 characters. The TX ring accepts whole lines without waiting for serial transmission. A full queue or ring has an explicit counter.

| Command | Reading or action |
|---|---|
| `help` | Lists commands. |
| `status` | Slot vector address, confirmation state, ticks, latest min/mean/max in raw ADC counts, processed blocks, worst measured task calculation and observed IRQ gap, planned pause and reset flags. |
| `errors` | Health bitmask, dropped blocks, DMA/IRQ timing faults, receive-full events, USART errors and rejected TX lines. |
| `log` | Most recent eight application events with RTOS tick and event argument. This ring starts empty at each boot. |
| `stacks` | Minimum remaining words observed so far for sensor, supervisor, CLI and idle task stacks. Each word has four bytes. |
| `fault` | Reads the retained HardFault PC, LR, CFSR and HFSR if available. This data lives in SRAM and can disappear on power loss. |
| `reset` | Requests a system reset, including another bootloader update window. |
| `stall` | Intentionally stops acquisition and sets the fault-injection bit. The supervisor stops feeding IWDG. Use a confirmed image to measure reset recovery. |

Health mask bits 0 through 7 mean insufficient samples, CLI heartbeat stalled, DMA error, ADC overrun, dropped block, ambiguous IRQ timing, injected stall and confirmation failure. UART overflow counts diagnose the console independently of the sensor. RCC_CSR flags are captured and cleared once in the application. Bit 29 denotes an IWDG reset. The reset reason can contain multiple flags.

## Timing measurements on your board

Record the result of `status` after confirmation. Compare `blocks` and `ticks` over a 10 s interval. The expected increment is approximately 1,562 or 1,563 valid blocks per 10,000 ticks when `drops` and timing faults stay zero. These clocks share HSI. An independent scope or counter is required to verify absolute sample frequency. Connect a high-impedance probe to Arduino A1 (CN8 pin 2) and ground. SENTINEL dedicates A1 to the push-pull TIM2_CH2 output. Leave it free of other driven signals. Its nominal 10 kHz, 50% waveform shares the very counter that triggers ADC1. Combine this reading with the processed-block count and error flags to verify both the trigger cadence and the acquisition path.

`awake_permille` estimates raw CPU awake time over the last 100 ms as 1000 × (wall − WFI time) / wall. Divide by ten for percent. Interrupt service and scheduler overhead count as awake. Counter read and sleep-entry/exit overhead bound its accuracy. Debugger halt or debug sleep settings can distort it. Report quiet-console and sustained CLI traffic separately, with the firmware identity and test duration. **Below 10% is a measurement target.** `dsp_max_us` bounds observed accepted-block processing from the first ownership check to the second, including preemptions. `irq_gap_max_us` is inter-service time; it cannot isolate interrupt entry latency.

## Relevant silicon limitations

ES0298 §2.2.7 calls for a delay between enabling peripheral clocks and accessing registers. The drivers use an RCC readback. The idle hook includes three NOPs after WFI per §2.2.3. The destination ADC clock is enabled before TIM2 emits trigger events and its prescaler is kept constant, addressing §2.8.2. The ADC sequencer is configured only when idle with hardware triggering (§2.6.1). The UART uses RXNE and explicit line terminators so it does not depend on IDLE-frame detection (§2.13.1). Internal supply noise can affect ADC accuracy (§2.2.8). The displayed mean averages 64 samples; it is an uncalibrated code reading. Consult ST's additional ART settings and noise recommendations when measuring analog accuracy. Record the silicon revision and board assembly revision when collecting evidence. [STM32F446xC/xE errata ES0298](https://www.st.com/resource/en/errata_sheet/es0298-stm32f446xcxe-device-errata-stmicroelectronics.pdf)
