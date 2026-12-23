---
kind: added
---
Add support for the ESP32-C3 SuperMini

## Release Note
The ESP32-C3 SuperMini is now a supported board

The 433 MHz transmitter goes on GPIO3 by default. The onboard status LED is used, but its patterns show inverted for now: lit when they should be off, and off when they should be lit.

- Add `boards/ESP32-C3-SuperMini.defaults`, which shares its build variant with the Seeed Xiao ESP32C3
