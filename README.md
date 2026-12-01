# SENTINEL

## What is it?

SENTINEL is software for an **STM32 NUCLEO-F446RE** board. It reads a voltage from a sensor and lets you check the readings on your computer over USB.

## Why use it?

A bad software update can stop a device from working. SENTINEL keeps the previous version on the board so it can go back to it if the new version fails its first startup check.

## How do I run it?

1. On Ubuntu, [install the tools](docs/board-test.md#build-on-ubuntu). Open a terminal in the SENTINEL folder and run `make check`. You can do this part without a board.
2. Plug the Nucleo into your computer using its ST-LINK USB port. Connect the board's **A0** pin to **GND** for the first test.
3. Follow the [first upload steps](docs/board-test.md#2-provision-a-and-verify-acquisition) to put SENTINEL on the board and open the USB terminal.
4. Type `status`. If it shows `healthy_confirmed=1` and the `blocks` count keeps rising, the board is running and taking readings.

Once that works, you can [try a deliberately bad update](docs/board-test.md#3-prove-rollback-while-a-is-confirmed) and see whether the board returns to the working version.

The software builds and passes the computer tests. The physical board tests are still pending. [Test results](evidence/README.md)
