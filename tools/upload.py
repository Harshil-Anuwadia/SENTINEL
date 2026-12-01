#!/usr/bin/env python3
"""Stage a slot-linked SENTINEL image through the Nucleo's wired serial port."""
import argparse
from dataclasses import dataclass
from pathlib import Path
import struct
import sys
import time


SLOTS = {"A": 0x08020000, "B": 0x08040000}
SLOT_SIZE = 128 * 1024
CHUNK = 128
VECTOR_BYTES = 113 * 4


class UploadError(Exception):
    """The transfer could not continue."""


class DeviceRejected(UploadError):
    """The bootloader explicitly returned ERR."""


class CommitUnknown(UploadError):
    """END was attempted but no definitive response arrived."""


def stm32_crc(data: bytes) -> int:
    """RM0390 CRC_DR word writes: little-endian load, MSB-first LFSR."""
    crc = 0xFFFFFFFF
    padded = data + b"\xff" * (-len(data) % 4)
    for (word,) in struct.iter_unpack("<I", padded):
        crc ^= word
        for _ in range(32):
            high_bit = crc & 0x80000000
            crc = (crc << 1) & 0xFFFFFFFF
            if high_bit:
                crc ^= 0x04C11DB7
    return crc


@dataclass(frozen=True)
class Image:
    slot: str
    data: bytes
    crc: int


def load_image(slot: str, path: Path) -> Image:
    with path.open("rb") as file:
        data = file.read(SLOT_SIZE + 1)
    if not VECTOR_BYTES + 2 <= len(data) <= SLOT_SIZE:
        raise UploadError(f"{path}: image must fit the {SLOT_SIZE}-byte slot and contain vectors")
    sp, reset = struct.unpack_from("<II", data)
    if sp % 8 or not (0x20000200 < sp <= 0x20020000):
        raise UploadError(f"{path}: invalid initial stack pointer 0x{sp:08x}")
    pc = reset & ~1
    base = SLOTS[slot]
    if not (reset & 1 and base + VECTOR_BYTES <= pc and pc + 2 <= base + len(data)):
        raise UploadError(f"{path}: reset vector 0x{reset:08x} is invalid for slot {slot} at 0x{base:08x}")
    return Image(slot, data, stm32_crc(data))


def send(port, line: bytes) -> None:
    frame = line + b"\n"
    if port.write(frame) != len(frame):
        raise UploadError("incomplete serial write")


def discover(port, timeout: float) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        send(port, b"HELLO")
        # Re-probe regularly while the application still owns the port.
        probe_end = min(time.monotonic() + 0.25, deadline)
        while (remaining := probe_end - time.monotonic()) > 0:
            port.timeout = remaining
            frame = port.read_until(b"\n", 128)
            if frame in (b"READY A\n", b"READY A\r\n"):
                return "A"
            if frame in (b"READY B\n", b"READY B\r\n"):
                return "B"
            if not frame:
                break
    raise UploadError("no bootloader response; close serial monitors, then reset during discovery")


def expect(port, message: bytes, timeout: float, *, ignore_ready: bytes = b"") -> None:
    deadline = time.monotonic() + timeout
    while (remaining := deadline - time.monotonic()) > 0:
        port.timeout = remaining
        frame = port.read_until(b"\n", 128)
        if not frame.endswith(b"\n"):
            raise UploadError(f"missing or incomplete reply while waiting for {message.decode()}")
        reply = frame[:-1].removesuffix(b"\r")
        if reply == message:
            return
        if ignore_ready and reply == ignore_ready:
            # A repeated HELLO can cross an earlier READY in the serial buffers.
            continue
        if reply == b"ERR":
            raise DeviceRejected(f"bootloader rejected command while waiting for {message.decode()}")
        raise UploadError(f"unexpected serial reply {reply!r}")
    raise UploadError(f"timeout waiting for {message.decode()}")


def stage(port, image: Image, timeout: float = 10, progress=None) -> None:
    size = len(image.data)
    send(port, f"BEGIN {image.slot} {size} {image.crc:08X}".encode("ascii"))
    expect(port, b"OK", timeout, ignore_ready=f"READY {image.slot}".encode("ascii"))
    for offset in range(0, size, CHUNK):
        payload = image.data[offset:offset + CHUNK]
        send(port, f"DATA {offset} {payload.hex()}".encode("ascii"))
        expect(port, b"OK", timeout)
        if progress:
            progress(offset + len(payload), size)
    try:
        send(port, b"END")
        expect(port, b"STAGED", timeout)
    except DeviceRejected:
        raise
    except (OSError, UploadError, KeyboardInterrupt) as exc:
        raise CommitUnknown("END acknowledgement unavailable. Let the trial boot finish, then check the application status and slot before another upload.") from exc


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--inspect", metavar=("SLOT", "BIN"), nargs=2,
                      help="validate a raw binary and print its STM32 CRC offline")
    mode.add_argument("--port", help="ST-LINK virtual serial port, e.g. /dev/ttyACM0")
    parser.add_argument("--slot-a", metavar="BIN", type=Path)
    parser.add_argument("--slot-b", metavar="BIN", type=Path)
    parser.add_argument("--expect-target", choices=("A", "B"),
                        help="stop before erase if the writable slot differs")
    parser.add_argument("--wait", type=int, default=20, help="seconds to look for the reset window (default 20)")
    args = parser.parse_args(argv)
    try:
        if args.inspect:
            slot, filename = args.inspect
            if slot not in SLOTS:
                parser.error("--inspect SLOT must be A or B")
            image = load_image(slot, Path(filename))
            print(f"slot={slot} base=0x{SLOTS[slot]:08x} length={len(image.data)} crc={image.crc:08X}")
            return 0
        if not args.slot_a or not args.slot_b or args.wait <= 0:
            parser.error("supply --slot-a, --slot-b and a positive --wait for a serial upload")
        images = {slot: load_image(slot, path) for slot, path in (("A", args.slot_a), ("B", args.slot_b))}
        try:
            import serial
        except ImportError as exc:
            raise UploadError("serial upload requires pyserial 3.5 (Debian/Ubuntu: python3-serial)") from exc
        with serial.Serial(args.port, baudrate=115200, timeout=0.25, write_timeout=2) as port:
            port.reset_input_buffer()
            print("Looking for the bootloader. Press and release RESET on the Nucleo now.", flush=True)
            target = discover(port, args.wait)
            if args.expect_target and args.expect_target != target:
                raise UploadError(f"device offered {target}, expected {args.expect_target}; no erase requested")
            image = images[target]
            print(f"Uploading slot {image.slot}, {len(image.data)} bytes, CRC {image.crc:08X}.", flush=True)

            def show_progress(written, size):
                if written % 16384 == 0 or written == size:
                    print(f"  {written}/{size} bytes acknowledged", flush=True)

            stage(port, image, progress=show_progress)
        print(f"Slot {image.slot} staged. Check the application's diagnostics for health confirmation.")
        return 0
    except CommitUnknown as exc:
        print(f"Update outcome unknown: {exc}", file=sys.stderr)
        return 3
    except (UploadError, OSError, KeyboardInterrupt) as exc:
        print(f"Upload stopped: {exc or 'interrupted'}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
