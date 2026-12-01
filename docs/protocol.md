# Wired UART firmware update

The Nucleo's ST-LINK USB virtual COM port carries the update on USART2 at 115200 baud, 8 data bits, no parity, 1 stop bit, and no flow control. Close any serial monitor before opening the uploader. The PC chooses the raw binary after the bootloader identifies its writable slot. This works for a blank application area and for later updates.

## Install and run

From the repository root, build the images with `make`. Use Python 3.9 or newer. On Ubuntu the serial driver for Python is available as `python3-serial`. A virtual environment with `python -m pip install pyserial==3.5` also works. Offline image inspection only needs Python's standard library.

```sh
python3 tools/upload.py --inspect A build/app_a.bin
python3 tools/upload.py --inspect B build/app_b.bin
python3 tools/upload.py --port /dev/ttyACM0 \
    --slot-a build/app_a.bin --slot-b build/app_b.bin
```

Install the bootloader via ST-LINK once using the [board setup guide](board-test.md#2-provision-a-and-verify-acquisition). Run the uploader and tap the black RESET button while it searches. A bootloader with no valid image stays in recovery. On a board with a confirmed application, the uploader latches the bootloader's short entry window during reset. A bare `HELLO` can also select recovery, so close programs probing the virtual COM port while testing autonomous boot.

A blank application area should offer A. After the first healthy A confirms, repeat the command to install B. To run the rollback milestone, first observe confirmed A in the application. The target guard stops before requesting an erase if the device offers A.

```sh
make failing-b
python3 tools/upload.py --port /dev/ttyACM0 --expect-target B \
    --slot-a build/app_a.bin --slot-b build/trial_fail_b.bin
```

## Wire format

Commands are single ASCII lines with LF. Hexadecimal fields accept upper or lower case. All offsets and lengths are decimal byte counts. The host waits for each complete reply before transmitting the next line, including while flash erase stalls instruction fetches. There is one writer and one outstanding command.

| Host | Device reply | Effect |
| --- | --- | --- |
| `HELLO` | `READY A` or `READY B` | Starts a session and advertises the writable slot. Discards a partial transfer in RAM. |
| `BEGIN B <length> <8-digit-CRC>` | `OK` | Checks target and size, prepares the selected slot, acknowledges after erase. |
| `DATA <offset> <hex-bytes>` | `OK` | Writes the exact next offset, at most 128 bytes. The final chunk may end on a partial word. |
| `END` | `STAGED` | Checks total length, vectors and entire image CRC, commits candidate metadata, drains TX and resets. |
| Invalid command, offset, chunk, target or validation failure | `ERR` | Aborts the session. Start again with `HELLO`. |

For example, `DATA 128 00112233` writes four bytes at offset 128. The offset must equal the total previously acknowledged byte count. A nonfinal chunk must be a whole number of four-byte words. The bootloader programs erased-value bytes (`FF`) for the unused part of the final word. The announced length excludes those padding bytes.

## Image and CRC contract

Slot A begins at `0x08020000` and slot B at `0x08040000`. Each holds 131072 bytes. The uploader checks the initial stack pointer for 8-byte alignment and the allowed range `(0x20000200, 0x20020000]`. The low 512 bytes of SRAM are reserved. It checks the reset vector's Thumb bit and that its first halfword falls wholly inside the chosen image after the 452-byte vector table. A complete image must be at least 454 bytes. These structural checks catch a swapped A/B binary. The host cannot infer the correctness of every absolute address from a stripped binary. Use the Makefile's matching slot-specific link for each input.

Reset the STM32 CRC unit to `0xFFFFFFFF`. Take bytes in increasing flash address, form each little-endian 32-bit word, and write it once to `CRC_DR`. Within each word the polynomial division consumes the most significant bit first with polynomial `0x04C11DB7`. Use the final register value directly, with no reflection or final XOR. For file bytes `78 56 34 12` the single word is `0x12345678` and the CRC is `DF8A8A2B`. For ASCII `123456789` with three trailing `FF` bytes it is `D9020D98`. Python's common `zlib.crc32` uses a different convention. [ST RM0390, chapter 4](https://www.st.com/resource/en/reference_manual/dm00135183-stm32f446xx-advanced-arm-based-32-bit-mcus-stmicroelectronics.pdf#page=88)

## Recovery and observations

- Before sending `END`, a lost reply or disconnect leaves the target uncommitted. Press RESET, rerun the uploader and restart from byte zero. The confirmed slot is preserved. On first provisioning there may be no confirmed image, in which case the next boot offers recovery.
- If the uploader exits with code 3, it sent or attempted `END` and missed a definitive response. The device may already have staged and booted the trial. Let the device complete its health window. Reopen the diagnostics CLI and issue `status`. The `vectors` address identifies A or B, and `healthy_confirmed=1` indicates the supervisor passed its gate. Use both fields to decide whether to retry. A second automatic upload could select the other slot.
- Exit code 0 means the bootloader acknowledged the durable candidate record. Confirmation comes later from the application supervisor. Exit code 1 covers a local validation/serial failure or an explicit device rejection. The uploader leaves the board's reset under operator control.
- A deliberate reset during an unconfirmed trial consumes that attempt. Delay reset-based inspection until the health window has elapsed. A rejected candidate can be replaced over UART. A missing or damaged bootloader requires ST-LINK recovery.
- CRC detects accidental corruption. The MVP accepts unsigned firmware from a connected writer and provides no version counter or anti-downgrade policy.

## Host verification

```sh
python3 -m unittest discover -s tests -p 'test_upload*.py' -v
# Repeat using the actual ARM-linked images in the pseudo-terminal test.
make
SENTINEL_BIN_DIR=build python3 -m unittest discover -s tests -p 'test_upload*.py' -v
```

The host tests compile the actual bootloader command parser and shared C CRC/vector checks, with flash writes directed into RAM. They exercise malformed offsets and lengths, bad CRC, cross-linked images, a short final word, reconnect, and a missing final reply. On POSIX with pyserial, a pseudo-terminal also connects the normal Python CLI entry point to the compiled C peer. Physical serial timing, on-chip CRC peripheral behavior, flash erase/program and reset remain board tests.
