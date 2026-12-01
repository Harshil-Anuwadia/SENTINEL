# Boot, update and recovery

## Where the bytes live

All end addresses below are exclusive. The F446RE has one 512 KiB physical flash bank. Erasing an application sector stalls instruction fetches from that bank. Acquisition runs only in the application. Erases run in the bootloader. [ST RM0390, chapters 2 and 3](https://www.st.com/resource/en/reference_manual/dm00135183-stm32f446xx-advanced-arm-based-32-bit-mcus-stmicroelectronics.pdf)

| Sectors | Start | End | Capacity | Owner |
|---|---|---|---:|---|
| 0–1 | 0x08000000 | 0x08008000 | 32 KiB | Boot vectors and code |
| 2 | 0x08008000 | 0x0800C000 | 16 KiB | Journal page 0 |
| 3 | 0x0800C000 | 0x08010000 | 16 KiB | Journal page 1 |
| 4 | 0x08010000 | 0x08020000 | 64 KiB | Reserved |
| 5 | 0x08020000 | 0x08040000 | 128 KiB | A |
| 6 | 0x08040000 | 0x08060000 | 128 KiB | B |
| 7 | 0x08060000 | 0x08080000 | 128 KiB | Reserved |

The linker produces a separate absolute binary for each application base. At byte zero of each binary is its 113-word F446 vector table. Verification checks that MSP is 8-byte aligned and in (0x20000200, 0x20020000], allowing the initial stack to start at the end of SRAM. The reset vector must have the Thumb bit set and point to a complete halfword inside the declared image after its vectors. This immediately catches an A/B mix-up on these builds. It does not validate every pointer or establish who produced the binary.

## One trial per staged image

| Durable state | If reset happens now |
|---|---|
| Empty | Wait indefinitely for HELLO. The first upload targets A. |
| Stable with confirmed A | Verify A, then launch A. An upload may only erase B. |
| Staged B with confirmed A | Verify B. Append and read back an attempted record before executing B. If B fails verification or the attempt cannot be recorded, use verified A. |
| Attempted B with confirmed A | A reset consumes B's trial regardless of its cause. Launch verified A. Only B can replace A as confirmed, by calling the confirmation API while actually running at B's VTOR. |
| Stable with confirmed B | Verify and run B. Future uploads target A. |

Boot always verifies the selected image's vectors and CRC. The previous confirmed slot is preserved during the entire update and first trial. If a first-ever trial fails, there is no earlier confirmed slot and the device waits for another upload. If the confirmed image itself becomes corrupt and no valid staged candidate exists, recovery also waits for an upload. After a successful confirmation the previous image becomes eligible for overwrite. A failure of an already confirmed application triggers the watchdog and reboots that same confirmed image. Recovery then uses the UART boot window.

Only the health supervisor authorizes confirmation. In particular, a power cut between the attempted commit and the jump may consume the trial before a single application instruction runs. This trades an occasional unnecessary rollback for a finite number of attempts. Re-upload the image to try it again.

## Flash journal

Each page holds 256 fixed 64-byte records. The uint32 fields are magic/version, wrapping sequence number, phase, confirmed slot/length/CRC, candidate slot/length/CRC, five zero words, a CRC of words 0–13, and a fixed commit word. Slots encode A=0, B=1, none=2. Phases encode stable=0, staged=1, attempted=2. The CRC uses the same word recurrence as image verification, implemented in portable C for metadata.

Boot scans both pages. It checks the commit marker, magic, CRC and field constraints, then selects the newest sequence using half-range unsigned serial arithmetic. Pages retain at most 512 records. A new record is written in fresh erased words, read back word-by-word and committed last. A torn record is skipped, including when deciding where to append. Before staging, the writer reserves two free records for the attempt and the confirmation. If space is short it first erases the page that does **not** contain the current newest record. App confirmation only appends. A fresh upload durably discards any old staged/attempted candidate before erasing its sector.

The recoverability argument assumes an interrupted operation affects the addressed word or sector and that the other sector remains readable. The host test injects incomplete word programs, including a committed final word followed by a lost success indication, and partial erases in two directions. It exercises generation wrap, damaged CRC, first installation, confirmation, retry and fallback. Real electrical behavior can exceed this model. RM0390 §3.5 explicitly disclaims the contents of flash on reset during erase/program. Bench-test brownout and reset under load. Record the board's BOR option, supply decay and silicon revision. A product with power-fail requirements needs power supervision and sufficient hold-up energy for its specified writes. This project leaves option bytes at the board's existing settings. [ST RM0390 §3.5](https://www.st.com/resource/en/reference_manual/dm00135183-stm32f446xx-advanced-arm-based-32-bit-mcus-stmicroelectronics.pdf) [ST DS10693, power and flash characteristics](https://www.st.com/resource/en/datasheet/stm32f446re.pdf)

## CRC and wire behavior

The bootloader enables the STM32 CRC peripheral, resets its data register to 0xFFFFFFFF and feeds 32-bit words read from flash. Each word is assembled little-endian from file bytes. For each word the polynomial is 0x04C11DB7 with MSB-first processing, no input/output reflection and no final XOR. The last word is padded with 0xFF at its high byte positions. For file bytes `78 56 34 12`, the word is 0x12345678 and the expected result is 0xDF8A8A2B. Standard zlib CRC-32 has different conventions. CRC provides accidental-corruption detection. Authentication, signed manifests and version-based downgrade prevention are outside the MVP. [ST RM0390, CRC calculation unit](https://www.st.com/resource/en/reference_manual/dm00135183-stm32f446xx-advanced-arm-based-32-bit-mcus-stmicroelectronics.pdf)

The bootloader listens on USART2 at 115200 8N1 for 1.5 nominal seconds after reset. On the first valid HELLO it holds the session. After 15 seconds of idle time in an established session it resets and restarts normal selection. With no bootable image it waits indefinitely for a connection. The DWT cycle counter measures these windows against the 16 MHz HSI.

| Host request, terminated by LF | Response, terminated by LF |
|---|---|
| HELLO | READY A or READY B names the writable slot. A repeated HELLO discards in-memory transfer progress. |
| BEGIN B 14258 0123abcd | OK after checking the negotiated slot and length, retiring earlier staging if needed and erasing the target |
| DATA 0 followed by one space and hex-encoded bytes | OK after program and readback. Offset is decimal, monotonic, and starts at zero. Up to 128 raw bytes per request. |
| END | STAGED after complete length, vector/CRC validation and journal commit, followed by transmit-complete and a system reset |
| Invalid request or hardware failure | ERR, then restart with HELLO and BEGIN |

All chunks except the last contain a multiple of four bytes. Stop-and-wait handshake serializes flash writes and UART traffic. Power loss or host disconnect before END leaves the good slot intact under the journal model. If the final acknowledgment is lost after the journal committed, inspect the running slot before retrying. A STAGED acknowledgment establishes durable staging only. Confirmation happens later.

## Handover and watchdog

The handover begins in privileged thread mode. Boot masks interrupts, stops SysTick, disables and clears each implemented NVIC bank, clears pending SysTick/PendSV, resets its USART/GPIO/CRC peripherals and stops its cycle counter. It leaves HSI as the system clock. It starts and feeds IWDG, sets VTOR and executes DSB/ISB. A naked assembly tail sets privileged MSP mode, clears BASEPRI and FAULTMASK, installs the image's MSP and branches directly to its Thumb reset handler without using the old stack. PRIMASK stays set until SENTINEL's reset handler initializes its data/BSS and vectors. RCC reset flags survive handover for diagnostics.

The IWDG uses PR=4 (divide by 64) and RLR=1499. The nominal interval is 1500 × 64 / 32000 = 3.0 seconds. DS10693 Table 42 gives an LSI range of 17–47 kHz under its conditions, which gives approximately 2.04–5.65 seconds. Verify timing on the actual board with debugger freeze disabled. Only the supervisor feeds in the application. Boot assumes software-start IWDG option WDG_SW=1, as on a factory-default target. A board configured to auto-start IWDG requires a different loader timing/service plan, including the open window and flash erase. [ST DS10693, Tables 42 and 48](https://www.st.com/resource/en/datasheet/stm32f446re.pdf) [ST RM0390, independent watchdog](https://www.st.com/resource/en/reference_manual/dm00135183-stm32f446xx-advanced-arm-based-32-bit-mcus-stmicroelectronics.pdf)

The driver uses x32 parallelism on a 2.7–3.6 V supply. A 128 KiB erase can take up to two seconds under the datasheet's table conditions. HCLK is 16 MHz. Each operation checks controller errors, locks the controller on completion and verifies programmed words. After an erase it disables, resets and restores the flash instruction/data caches before reading the affected addresses. ES0298 §2.2.12 describes a distinct cross-bank read-while-write cache limitation in dual-bank mode. This layout uses a single physical bank and relies on flash stalls. Review the observed device revision against ES0298 when adding peripherals or changing the clock/cache configuration. [ST DS10693, Table 48](https://www.st.com/resource/en/datasheet/stm32f446re.pdf) [ST ES0298, Rev 8](https://www.st.com/resource/en/errata_sheet/es0298-stm32f446xcxe-device-errata-stmicroelectronics.pdf)
