---
kind: added
---
Add support for the ESP32-C3 SuperMini

## Release Note
The ESP32-C3 SuperMini is now a supported board

The 433 MHz transmitter goes on GPIO3 by default. The onboard LED shows the hub's status.

- Add `boards/ESP32-C3-SuperMini.defaults`, which shares its build variant with the Seeed Xiao ESP32C3
- Add `OPENSHOCK_LED_ACTIVE_LOW` to board fragments, stamped into the board descriptor as `OPENSHOCK_BOARD_FLAG_LED_ACTIVE_LOW`; `MonoLedDriver` inverts its output when it is set
