# Board bring-up and acceptance tests

All observations in this guide are **expected** until someone records a physical run. Start with a fresh NUCLEO-F446RE or a board whose existing program can be replaced. Keep the wired recovery path available throughout. Log the firmware hashes, board marking and supply for each run.

## Build on Ubuntu

Install Arm GCC and its matching C library, GNU Make, a host C compiler, Python 3.10+ with pyserial, and OpenOCD. On Ubuntu 24.04, install them with:

```sh
sudo apt install build-essential gcc-arm-none-eabi binutils-arm-none-eabi \
  libnewlib-arm-none-eabi openocd python3 python3-serial
make -j4 check
```

Run `make` for a build without tests. Run either make command from the project folder. The firmware files go in `build/`. If you downloaded the ZIP, you can check the supplied binaries before rebuilding with `sha256sum -c evidence/firmware.sha256`. A different compiler can produce different binaries.

## 1. Wire the board and preserve an existing image

| Board connection | Use for this build |
|---|---|
| ST-LINK USB connector, normal ST-LINK-to-target jumpers installed | USB power, SWD programming and the ST-LINK virtual COM port. Use a data-capable cable. |
| Arduino **A0 / PA0**, CN8 pin 1 | ADC1_IN0. For the first run connect to board GND. For a variable input use a 10 kΩ potentiometer between board 3V3 and GND, with its wiper on A0. Keep A0 between GND and VDDA. |
| Arduino **A1 / PA1**, CN8 pin 2 | Timing output. Use a high-impedance scope probe with common ground or leave it open. The pin is driven by TIM2_CH2. |
| LD2 / PA5 | Green LED toggles on healthy 100 ms supervisor checks after confirmation. |
| PA2 TX and PA3 RX, AF7 | Onboard ST-LINK VCP carries USART2 by default. No fly wires or USB-to-UART adapter are needed. |
| Black RESET button | Enters the custom bootloader on each reset. Use the labeled RESET button when prompted. |

Leave BOOT0 in its normal main-flash boot setting. The loader assumes WDG_SW=1 and word programming at 2.7–3.6 V. A board configured for hardware-start watchdog needs a different bootloader timing plan. To examine a previously modified board, read FLASH_OPTCR at 0x40023C14 via a debugger. WDG_SW is bit 5 and BOR_LEV occupies bits 3:2. Record the existing settings. The firmware leaves option bytes alone. Check MB1136 solder bridges and the table for F446RE if your VCP is disconnected. [ST UM1724, table 19 and solder bridges](https://www.st.com/resource/en/user_manual/dm00105823-stm32-nucleo64-boards-mb1136-stmicroelectronics.pdf) · [ST DS10693](https://www.st.com/resource/en/datasheet/stm32f446re.pdf)

Optional backup of readable internal flash on an existing board, from the project root. This halts the board briefly and writes a 512 KiB backup to your current folder. It does not back up option bytes.

```sh
openocd -f board/st_nucleo_f4.cfg \
  -c "init; reset halt; mdw 0xE0042000 1; mdw 0x40023C14 1; dump_image before-sentinel.bin 0x08000000 0x80000; reset run; shutdown"
```

The first register read is DBGMCU_IDCODE. Keep the whole value and board revision with your results. If Linux denies device access, install your distribution's ST-LINK udev rules and obtain serial-port access (typically the dialout group). The OpenOCD configuration can be changed via `BOARD_CFG=...` if a particular installation uses another board script.

## 2. Provision A and verify acquisition

Connect the board through its ST-LINK USB port and wire A0 to GND as described above. Back up any firmware you need before continuing. From the project folder, install the bootloader and find the board's serial port:

```sh
make flash-boot
python3 -m serial.tools.list_ports -v
```

Close other serial programs, replace `/dev/ttyACM0` with the port you found, and run the uploader. Press the black RESET button when the uploader asks.

```sh
python3 tools/upload.py --port /dev/ttyACM0 --expect-target A \
  --slot-a build/app_a.bin --slot-b build/app_b.bin
```

A fresh or metadata-empty device offers A. On a previously provisioned board, the uploader stops before erase if the writable slot differs. Read the running slot and choose the appropriate test for that board.

After the uploader reports `STAGED`, wait a few seconds and open the serial terminal. Use Ctrl+] to exit.

```sh
python3 -m serial.tools.miniterm --eol LF -e /dev/ttyACM0 115200
```

Type `status` and `errors`. The expected healthy result is `vectors=0x8020000`, `healthy_confirmed=1`, a rising `blocks` count, a near-zero grounded input, and `health_mask=0x0`.

Collect `status`, `errors`, `log`, `fault` and `stacks`. Save the terminal transcript. A confirmation event should follow the initial reset event. One planned sampling gap is counted during confirmation. With A0 initially at GND and later driven near midscale and 3V3, verify that the raw mean tracks those three levels and that min ≤ mean ≤ max. ADC codes range from 0 to 4095. For a quantitative claim measure the actual A0 voltage and reference rail and record the error.

Probe A1 against GND. Measure frequency and duty cycle on an independent instrument. The nominal settings predict 10 kHz and 50%. Record frequency in Hz and its percentage deviation. A1 demonstrates timer cadence. Growing completed-block counts and zero ADC/DMA errors demonstrate conversion and transfer progress.

## 3. Prove rollback while A is confirmed

Save A's status and hashes first. Close the terminal. The following command deliberately puts an application that withholds confirmation and watchdog feeds into the *inactive B sector*. Press RESET during discovery. The target guard requires the board to offer B.

```sh
make failing-b
python3 tools/upload.py --port /dev/ttyACM0 --expect-target B \
  --slot-a build/app_a.bin --slot-b build/trial_fail_b.bin
```

After `STAGED`, leave the board running unattended for 12 seconds. The loader should try B once. B starts its tasks, fails the health gate and expires the IWDG. The next boot should run A. Reopen the terminal. Record `vectors=0x8020000`, confirmation, and `reset_flags` with bit 29 set (IWDGRSTF). Record the signal timing separately if you need a measured timeout. A stopwatch from the final upload acknowledgement includes two boot windows and application setup.

With A still healthy, repeat the command using **build/app_b.bin** in place of the deliberate failure. Check for `vectors=0x8040000` and `healthy_confirmed=1`. Tap RESET after confirmation and verify that B stays active. The next update should offer A.

## 4. Measure steady-state behavior and watchdog restart

| Experiment | Data to collect | Acceptance target |
|---|---|---|
| Quiet console, then regular diagnostic traffic | After confirmation, sample `status`, `errors` and `stacks` for 10 minutes per workload. Record first/last tick and block counts, range of `awake_permille`, maximum DSP time, maximum IRQ gap and stack margins. | No resets, zero drops and timing faults, increasing blocks. Compare 64 × Δblocks / elapsed seconds against the scope reading. Below 10% CPU awake time is an unverified target. State measurement method and workload. |
| CLI load | Send repeated `status` and `errors`, including an overlong line and ordinary back-to-back commands. Exercise normal interaction after the stress interval. | Clean recovery of line boundaries. Diagnostic losses under traffic are counted. Sample acquisition continues or the health supervisor explicitly reports a fault. |
| Confirmed-slot stall | On a confirmed image enter `stall`. Observe LD2, reset, the next app's vector base and reset flags. For accurate watchdog timing use the last feed as the start marker and capture NRST or restart on a logic analyzer. | IWDG resets the device and the same confirmed slot returns. Time from last feed is nominally 3.0 s, with an approximate 2.04–5.65 s oscillator-based range before additional reset/boot delay. |
| Hardware CRC | In a dedicated bootloader debugger session, enable the CRC clock, read back RCC_AHB1ENR, write 1 to CRC_CR, feed 0x12345678 to CRC_DR, read CRC_DR. Then reset and perform a normal update. | CRC_DR = 0xDF8A8A2B. A mistaken image CRC sent by a bench host at BEGIN should produce ERR on END and preserve the prior confirmed image. |
| HardFault evidence | On a bench-only image after confirmation, with the matching ELF loaded, cause a controlled undefined instruction in thread mode. Allow the warm reset and type `fault`. | PC/LR and fault-status registers can be associated with that ELF. A power cycle can clear SRAM. |

For timing tests, disconnect an actively halting debugger and check that debug watchdog freeze is disabled. FreeRTOS ticks and TIM5 both derive from HSI. Their agreement alone cannot establish an absolute frequency or a worst-case latency bound.

## 5. Exercise power interruptions

First verify the known-good A and recovery procedure. Use a recoverable test board. A pin reset and a loss of VDD exercise different hardware conditions. For power testing isolate all alternate supply paths, including USB, debug probes and signal leads that could back-power the target. Follow UM1724 if splitting ST-LINK and target power. Verify the target voltage with a scope and restore a stable rail before a retry.

| Interruption point | Expected recovery under the journal fault model |
|---|---|
| Inactive-sector erase, midway through DATA, or before the candidate commits | Earlier confirmed slot boots. A disconnected first installation returns to UART recovery. |
| During END or immediately after a lost final reply | Either the prior confirmed state survives, or one verified trial is staged. Allow the trial to finish and inspect status before uploading again. |
| After ATTEMPTED commits and before health confirmation | Previous confirmed slot boots, even when the first trial instruction had not yet executed. |
| During confirmation | Next boot uses either the last confirmed image or the newly committed candidate, according to which valid record survived. |
| During metadata rotation | The other metadata sector carries the last committed record. Check the running image CRC, sequence and chosen slot. |

For a 100-cut campaign, record the random seed or trigger delay, phase, power trace, reset flags, previous confirmed image, booted slot, confirmation and recovery outcome for **each** trial. Serial timestamps can locate erase and transfer windows. Use a dedicated bench build with GPIO markers or SWD breakpoints for the short journal phases. Exercise enough updates to force rotation, or fill the journal on a sacrificial target using complete valid records. An uninstrumented short run can miss rotation entirely. If a result differs, preserve both metadata sectors and the slot images via SWD before retrying.

A successful campaign characterizes the tested boards and supply profiles. ST explicitly qualifies flash behavior during interrupted operations. The host test assumes damage remains in the addressed word/sector. [RM0390 §3.5](https://www.st.com/resource/en/reference_manual/dm00135183-stm32f446xx-advanced-arm-based-32-bit-mcus-stmicroelectronics.pdf)

## Troubleshooting and debugging

- **No READY.** Use the ST-LINK USB port, close other serial programs, confirm the baud rate, then tap RESET while discovery is running. Recheck VCP routing and a data-capable cable. UART cannot repair a missing loader. Use SWD to reinstall `build/boot.elf` after preserving any evidence you need.
- **STAGED followed by recovery.** On first installation the trial may have failed without a confirmed fallback. Re-upload the normal A build. On a confirmed board inspect `vectors`, `reset_flags`, `errors` and `fault` before changing flash.
- **Debugger.** Start `openocd -f board/st_nucleo_f4.cfg` and use an Arm-capable GDB (for example `gdb-multiarch build/app_a.elf`). Connect with `target extended-remote :3333`. Select the ELF matching the running slot, then inspect `x/wx 0xe000ed08` for VTOR and `x/2wx 0x08020000` or `x/2wx 0x08040000` for the initial MSP/reset vector. Continue for normal timing, or reset into the loader. Flashing a raw application alone does not create its required journal record.
