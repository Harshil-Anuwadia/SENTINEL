# Release verification — 1 December 2026

This release was built and exercised on Linux. Compiler command lines in the logs display the local checkout path as `<checkout>`. No Nucleo, ESP32, CAN bus, oscilloscope or controllable board power supply was used.

| Release image | Link origin | Raw binary | Allocation |
|---|---:|---:|---:|
| Bootloader | 0x08000000 | 5,056 bytes | 32 KiB |
| Application A | 0x08020000 | 11,164 bytes | 128 KiB |
| Application B | 0x08040000 | 11,164 bytes | 128 KiB |
| Deliberately failing trial B | 0x08040000 | 9,832 bytes | 128 KiB |

The application images share code but have distinct reset vectors and SHA-256 digests. The failing trial retains acquisition and serial diagnostics while deliberately preventing confirmation. The optimizer removes its unreachable success path.

| Run | Observed outcome |
|---|---|
| [Clean release build](build.log) and [environment](environment.txt) | Arm GCC 15.3.1 compiled and linked all four ELF files with warnings treated as errors. |
| [Linked-image inspection](layout.log) | Every image fits its assigned erase region. All vectors were inspected. Initial MSP, reset entries, reserved vectors, live app handlers and static RAM placement passed. |
| [Host tests](host-tests.log) | 8,706 modeled interruption cases, additional journal/state/CRC/vector checks, 16 acquisition and health checks, and 11 Python integration/unit tests passed. |
| [Virtual serial test of release binaries](linked-uart.log) | The regular uploader transferred A and B to a native build of the production C command parser. The RAM-backed peer checked vectors and CRC. A mismatched target guard stopped before erase. |
| [Fresh-directory rebuild](rebuild.log) | Built from source without the original build directory, ran the complete acceptance suite and matched all four [release binary hashes](firmware.sha256). |
| [ST toolchain build](st-toolchain.log) | GNU Tools for STM32 14.3.1 compiled the four targets and passed layout checks. Its binaries differ from the release build. |
| [Bundled upstream file digests](vendor.sha256) | The source dependencies and license notices can be verified offline using `sha256sum -c evidence/vendor.sha256` from the repository root. |

The RAM model applies cuts during individual journal program and erase operations. It assumes the other sector remains readable. It does not model analog voltage decay, on-chip flash controller timing, ADC/DMA arbitration, the RTOS scheduler or the IWDG oscillator. The [board test plan](../docs/board-test.md) gives the physical measurements and expected outcomes for each unverified behavior.
