# SENTINEL

A fault-tolerant telemetry node for the **STM32 NUCLEO-F446RE**. It samples a 3.3 V analog equipment-monitoring input, computes the minimum, mean and maximum of each 64-sample block, and reports health over the board's USB virtual COM port. The same port installs updates through a custom bootloader. A new image gets one trial to prove that acquisition and the CLI are progressing. If the trial resets early, the bootloader returns to the previous confirmed image.

**Status:** compiled with Arm GCC and tested on a Linux host. Physical Nucleo bring-up is pending. The two 128 KiB application slots occupy separate erase sectors in one physical flash bank. The supplied updater is wired UART. An optional ESP32 Wi-Fi transport is documented separately.

| Implemented | Evidence available |
|---|---|
| Boot, app A, app B and a deliberate failing-B trial | Four Cortex-M4F ELF/raw images. The layout check reads all 113 vector entries, checks slot-relative placement, initial MSP, real IRQ handlers and image bounds. |
| Journal, trial selection, rollback and integrity | Native tests of the production C policy and journal, including 8,706 modeled interruptions, torn commit words, page rotation and sequence wrap. |
| Wired updater and CRC convention | Python-to-C protocol tests, including transfers of the actual A and B binaries through a virtual serial port, a full 128 KiB synthetic payload, wrong-slot refusal and loss of the final acknowledgement. |
| FreeRTOS, timer-triggered ADC, DMA, health gate, IWDG and CLI | Target code compiled. Sixteen native checks exercise the DMA and health predicates. ADC accuracy, interrupt timing, CPU use, physical UART, actual watchdog recovery and power-cut survival require a board. |
| ESP32 wireless OTA and CAN | Wi-Fi bridge design provided. CAN is a wired expansion. Neither transport has implemented hardware support in this release. |

[Build and test logs](evidence/) · [Board test plan](docs/board-test.md) · [Technical references](docs/references.md)

## Build and verify on Ubuntu

Use Bash, Make, Arm GCC/binutils for bare metal with the matching C library, a native C compiler, Python 3.10+ and pyserial 3.5. OpenOCD is needed for the first board flash. CMSIS and the FreeRTOS V10.3.1 kernel sources used here are included. No Cube project generator, HAL, LL or library downloads are part of the build.

A typical Ubuntu setup uses the following packages. The exact tools used for the shipped images are recorded in [the environment log](evidence/environment.txt). Ubuntu releases may supply Newlib or Picolibc as their Arm C library.

```sh
sudo apt install build-essential gcc-arm-none-eabi binutils-arm-none-eabi openocd python3 python3-serial
sha256sum -c evidence/vendor.sha256
make -j4 check
```

Run these commands from the repository root. A fresh clone builds all four images from the bundled source. The [GitHub Actions workflow](.github/workflows/firmware.yml) runs the dependency, cross-build, layout, host and virtual UART checks for pushes and pull requests to `main`.

The release ZIP also includes prebuilt firmware in `build/`. To verify those exact files, run `sha256sum -c evidence/firmware.sha256` immediately after extraction. A different Arm compiler or C library can produce different valid binaries.

| Target | Result |
|---|---|
| `make` | `build/boot.elf`, `build/app_a.elf`, `build/app_b.elf`, corresponding `.bin` images and link maps |
| `make test` | Native journal/policy, acquisition predicates and uploader tests. The virtual serial test uses POSIX and pyserial. |
| `make failing-b` | `build/trial_fail_b.bin` and symbols for the deliberate rollback exercise |
| `make check` | Host tests, four linked image checks and a required virtual-serial transfer of each real application binary |
| `make flash-boot` | Programs and verifies the bootloader with ST-LINK/SWD, then resets the target |

## First board run

1. Use a NUCLEO-F446RE with its normal ST-LINK jumpers, software-start watchdog option and a stable 3.3 V target rail. Connect the ST-LINK USB connector with a data cable. For a known input, jumper **Arduino A0 to GND**. Leave A1 free for the optional timing probe. [Wiring and backup instructions](docs/board-test.md)
2. Save any firmware you need from the board before proceeding. On a fresh board run `make flash-boot`. This replaces the existing program at the flash base. The loader waits for the first application if it has no valid image metadata.
3. Identify the port and provision slot A. Close serial monitors first. Press and release the black RESET button when the uploader starts probing. Replace the example port with the one listed for your board.

```sh
python3 -m serial.tools.list_ports -v
python3 tools/upload.py --port /dev/ttyACM0 --expect-target A \
    --slot-a build/app_a.bin --slot-b build/app_b.bin
```

4. After the uploader reports staging, allow the reset window and the application health check to finish. Open a serial terminal and type `status`, then `errors` and `stacks`. The expected healthy result is `vectors=0x8020000`, `healthy_confirmed=1`, an increasing `blocks` count, a near-zero grounded input, and `health_mask=0x0`. These are bench acceptance criteria. Enter Ctrl+] to exit the terminal.

```sh
python3 -m serial.tools.miniterm --eol LF -e /dev/ttyACM0 115200
```

5. With A confirmed, perform the [failing-B rollback exercise](docs/board-test.md#3-prove-rollback-while-a-is-confirmed) before installing healthy B. It demonstrates the difference between a transfer acknowledgement, a successful trial and a return to the previous slot.

## Source map

| Path | Where to start |
|---|---|
| [platform/startup.S](platform/startup.S), [ld/](ld/), [platform/fault.c](platform/fault.c) | Reset, vector table, three absolute link addresses and retained HardFault snapshot |
| [boot/main.c](boot/main.c), [boot/protocol.c](boot/protocol.c) | Recovery window, upload, verification, IWDG and handover |
| [shared/journal.c](shared/journal.c), [shared/flash.c](shared/flash.c), [shared/boot_api.c](shared/boot_api.c) | Commit-last journal, slot policy, physical writes, hardware CRC and confirmation |
| [app/acquisition.c](app/acquisition.c), [app/main.c](app/main.c), [app/console.c](app/console.c) | TIM2 → ADC1 → DMA2 → sensor task, supervisor and serial diagnostics |
| [tools/upload.py](tools/upload.py), [tests/](tests/) | Host uploader, interruption model, native protocol peer and integration tests |

[Architecture and design choices](docs/architecture.md) · [Boot and flash](docs/boot.md) · [Application and CLI](docs/application.md) · [Wire protocol](docs/protocol.md) · [Optional Wi-Fi transport](docs/wireless.md) · [Attribution](NOTICE.md)
