# Licensing and third-party software

Provenance and licensing terms for SENTINEL and bundled third-party components:

| Component | Provenance and terms |
|---|---|
| SENTINEL-specific files | Supplied under the [MIT license](LICENSE). |
| FreeRTOS kernel | V10.3.1 C sources, headers and GCC ARM_CM4F port from ST's installed STM32CubeL4 package **1.18.2**, Middlewares/Third_Party/FreeRTOS/Source. These kernel/port files are MCU-family independent. Original Amazon/FreeRTOS copyright and MIT notices are retained. [ST distribution](https://github.com/STMicroelectronics/STM32CubeL4/tree/v1.18.2) · [FreeRTOS kernel project](https://github.com/FreeRTOS/FreeRTOS-Kernel) |
| CMSIS-Core | Arm's GCC/Cortex-M4 header subset from Drivers/CMSIS/Core/Include in that same Cube release. CMSIS pack identifies 5.6.0 and core_cm4.h identifies V5.1.0. [Included Apache-2.0 license](third_party/cmsis-core/LICENSE) |
| F446 CMSIS device definitions | ST's stm32f446xx.h and system_stm32f4xx.h from [cmsis-device-f4 v2.6.10](https://github.com/STMicroelectronics/cmsis-device-f4/tree/v2.6.10). [Included license](third_party/cmsis-device/License.md) |
| Linked C library | The release binaries use the Arm Picolibc distribution's string/memory routines. Its distribution notices accompany the binaries. [Picolibc notices](third_party/runtime/Picolibc-notices.txt) |
| Development tools | Arm GNU toolchain, native host compiler, GNU Make, Python and pyserial. OpenOCD commands are provided for the board. These tools are installed separately. |

The register-level firmware includes CMSIS peripheral/core declarations and uses no ST HAL or LL drivers. Vendor documents remain available from their publishers. The file manifest of bundled upstream source is in [evidence/vendor.sha256](evidence/vendor.sha256).
