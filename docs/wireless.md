# Optional ESP32 wireless update design

The supplied firmware and Python uploader implement a wired UART update. This optional extension would add a Wi-Fi leg between a release server and an ESP32. It is a design for an additional module. The repository contains no ESP32 firmware, deployed server, or wireless test results.

## Connections

1. Start with the wired UART milestones and a working SWD recovery path. For the optional bridge use 3.3 V logic, common ground and an ESP32 dev board with a suitable supply for its Wi-Fi current peaks.
2. Dedicate the STM32 USART2 pins to the bridge. On MB1136 boards with the default ST-LINK virtual COM routing, PA2/PA3 are directed to ST-LINK. For the Arduino serial header route, check the board revision and schematic, disconnect SB13/SB14 and connect SB62/SB63 as described by ST. This removes the default virtual COM UART connection. Do not enable both transmitters on the same line. [ST UM1724, hardware layout and solder bridges](https://www.st.com/resource/en/user_manual/dm00105823-stm32-nucleo64-boards-mb1136-stmicroelectronics.pdf)
3. Connect the ESP32 UART TX to STM32 D0/PA3 (RX), and ESP32 UART RX to STM32 D1/PA2 (TX). Select ESP32 UART pins appropriate for the specific module and keep boot-strapping pins and flash pins available. Configure 115200 8N1, no flow control. [Espressif UART driver](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/peripherals/uart.html)
4. For the first demonstration, press the Nucleo's RESET button while the bridge probes for `HELLO`. For an unattended extension, add a suitable open-drain pull-down to NRST with a high-impedance released state. Test upload-session entry independently from Wi-Fi.

## Bridge firmware work

1. Fetch a manifest over HTTPS identifying board, release version, both slot-specific artifacts, lengths, SHA-256 digests and expected STM32 CRCs. Verify the server certificate and hostname, provision trusted CA material and use a valid time source. Download both artifacts to module storage before resetting the target, or fetch one identified by a previously verified bootloader query. The buffer/storage allocation must accommodate each 128 KiB slot plus metadata. [Espressif HTTPS client](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/protocols/esp_http_client.html)
2. Check file length, digest and targeting before requesting erase. Use the same `HELLO`, `BEGIN`, stop-and-wait `DATA`, and `END` sequence as the PC. Read `READY A/B` again immediately before selecting the file. Preserve the distinction between acknowledged staging and application health confirmation.
3. If Wi-Fi drops during download, leave the STM32 running. If UART drops during programming, apply the recovery rules in [the protocol guide](protocol.md). After a lost `STAGED` reply, allow the trial to finish and query the application before another transfer.
4. For a deployed fleet, add a signed manifest/image verified by a protected STM32 bootloader key and a power-loss-safe monotonic version policy. HTTPS authenticates the server to the ESP32. A device on the STM32 serial wires can still submit arbitrary firmware to this MVP.

## Acceptance test with the extra hardware

Record the ESP32 board and ESP-IDF revision, release ID, STM32 slot and both digests. Demonstrate a successful Wi-Fi download and UART delivery, reject a corrupt download before erase, test disconnect on each leg, and observe trial confirmation or rollback on the STM32. Keep these results separate from the wired tests. CAN is another optional *wired* transport and would require design of a CAN framing layer, a transceiver and a test bus.
