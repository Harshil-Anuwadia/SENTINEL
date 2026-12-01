#!/usr/bin/env python3
"""Check the delivered machine images and their interrupt tables using Arm binutils."""
import argparse
from pathlib import Path
import struct
import subprocess

IMAGES = {
    "boot": (0x08000000, 32 * 1024),
    "app_a": (0x08020000, 128 * 1024),
    "app_b": (0x08040000, 128 * 1024),
    "trial_fail_b": (0x08040000, 128 * 1024),
}
USED = {11: "SVC_Handler", 14: "PendSV_Handler", 15: "SysTick_Handler",
        16 + 38: "USART2_IRQHandler", 16 + 56: "DMA2_Stream0_IRQHandler"}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_image(name, base, capacity, folder, prefix):
    elf = folder / (name + ".elf")
    raw = (folder / (name + ".bin")).read_bytes()
    result = subprocess.check_output([prefix + "nm", "--defined-only", str(elf)], text=True)
    symbols = {}
    for line in result.splitlines():
        fields = line.split()
        if len(fields) == 3:
            address, kind, symbol = fields
            symbols[symbol] = (int(address, 16), kind)
    def address(symbol):
        return symbols[symbol][0]
    def verify(condition, message):
        require(condition, f"{name}: {message}")

    verify(452 < len(raw) <= capacity, "size outside flash allocation")
    vectors = struct.unpack_from("<113I", raw)
    verify(address("vectors") == base and base % 512 == 0, "VTOR alignment or origin")
    verify(vectors[0] == address("_estack") == 0x20020000, "initial MSP")
    verify(address("last_fault") == 0x20000000, "inconsistent retained fault address")
    verify(vectors[1] == (address("Reset_Handler") | 1), "reset entry address")
    verify(address("_sdata") >= 0x20000200 and address("_ebss") + 2048 <= vectors[0],
           "static RAM and MSP overlap")
    end = address("_sidata") + address("_edata") - address("_sdata")
    verify(base + len(raw) <= end <= base + capacity and end - base - len(raw) < 4,
           "binary extent inconsistent with linked load image")
    for index, target in enumerate(vectors[1:], 1):
        if target:
            verify(target & 1 and base + 452 <= (target & ~1) < base + len(raw),
                   f"vector {index} is outside executable flash or lacks Thumb bit")
    reserved_irqs = (61, 62, 79, 80, 82, 83, 85, 86, 88, 89, 90)
    reserved = [7, 8, 9, 10, 13] + [16 + irq for irq in reserved_irqs]
    verify(all(vectors[i] == 0 for i in reserved), "nonzero reserved vector")
    verify(all(vectors[i] for i in range(1, 113) if i not in reserved),
           "missing implemented vector")
    verify(vectors[3] == (address("HardFault_Handler") | 1), "HardFault handler")
    if name != "boot":
        for index, handler in USED.items():
            verify(symbols[handler][1] == "T" and vectors[index] == (address(handler) | 1),
                   f"vector {index} missing strong {handler}")
    undefined = subprocess.check_output([prefix + "nm", "-u", str(elf)], text=True)
    verify(not undefined.strip(), "unresolved symbols")
    print(f"{name:14} base=0x{base:08x} MSP=0x{vectors[0]:08x} "
          f"reset=0x{vectors[1]:08x} bytes={len(raw):5}/{capacity} vectors=113 OK")
    return raw


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path)
    parser.add_argument("--prefix", default="arm-none-eabi-")
    args = parser.parse_args()
    binaries = {name: check_image(name, *bounds, args.build_dir, args.prefix)
                for name, bounds in IMAGES.items()}
    require(binaries["app_a"] != binaries["app_b"], "A/B builds are identical")
    require(binaries["trial_fail_b"] != binaries["app_b"], "fault injection variant is identical")


if __name__ == "__main__":
    main()
