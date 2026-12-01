# Architecture

## A measurement from pin to console

```text
A0 / PA0 ── ADC1_IN0 ── ADC1_DR ── DMA2 stream 0 ch 0 ── M0 / M1 in SRAM
              ▲                                              │
TIM2 update ──┘                                transfer-complete interrupt
TIM2 CH2 ── A1 scope output                                  │
                                            FreeRTOS task notification
                                                            ▼
                                                   sensor task
                                            min / mean / max / blocks
                                                            │
                 PC terminal ◄── USART2 TX ring ◄── CLI ──────┘
```

At the nominal 16 MHz HSI clock, TIM2 overflows every 1,600 cycles. The ADC performs one conversion per trigger. DMA generates a task wakeup for each 64 samples. The processor can sleep between blocks. A static queue carries received CLI characters. Separate progress counters let the supervisor tell a quiet console from a task that stopped running. A static event log holds the last eight application events. [Timing, priorities and CLI field definitions](application.md)

## An update from file to confirmed image

```text
PC running tools/upload.py ── USB/ST-LINK VCP ── USART2 bootloader
                                                      │
                               READY names the writable sector
                                                      │
                           erase → program → readback → hardware CRC
                                                      │
                                   commit STAGED record → reset
                                                      │
                        verify → commit ATTEMPTED → start IWDG → jump
                                                      │
                    three healthy windows → pause ADC/DMA → commit good
                                                      │
                                             resume acquisition
```

An interrupted upload to B leaves confirmed A available under the journal's stated flash fault model. A reset after the attempt record makes A eligible to run immediately after the update window. An already confirmed application that stops making progress is restarted by IWDG. On first provisioning, recovery UART is the fallback until A confirms. [Selection rules, metadata format and electrical limits](boot.md)

## Why the boundaries are here

- **Link-time placement.** A and B reuse the same application objects with different linker origins. Absolute function addresses, literal pools and interrupt vectors match the chosen origin. The updater checks the reset vector before requesting an erase. The bootloader independently checks the programmed image before recording it as staged.
- **Single-bank service interruption.** Uploads run in a separate boot session. The supervisor deliberately pauses acquisition even for its confirmation check and exposes the gap in diagnostics. Journal rotation and image-sector erase take place in the loader. An operator updating firmware should expect a telemetry outage.
- **Hardware ownership.** The ADC and DMA run without a per-sample interrupt. The DSP task calculates local results, then validates the bank, generation, pending flags, elapsed time and acquisition epoch before publishing. Ambiguous timing becomes a health fault. [DMA ownership checks](application.md#who-owns-a-dma-buffer)
- **Warm-reset evidence.** Both images reserve the first 512 SRAM bytes. A HardFault handler switches to an emergency stack, records the stacked PC/LR and fault registers if readable, marks the record complete, then requests a reset. Startup leaves this area untouched. A short check guards against accidental corruption. Power removal can lose the record. The normal event log is per boot.
- **Trust model.** CRC and slot bounds detect accidental damage and linking mistakes. A trusted operator with serial access can install arbitrary code. Flash write protection and signed releases would require a separate provisioning design. [Optional wireless extension](wireless.md)
