---
kind: changed
breaking: true
---
Rebuild the firmware on the native ESP-IDF platform

## Release Note
The firmware now runs on Espressif’s native ESP-IDF platform. The move changes how the hub manages Wi-Fi, stores settings and controls the radio, status LEDs and serial console.

The 2.0.0 migration release carries settings over from 1.x during an over-the-air update. Returning to 1.x requires a USB flash and a fresh setup.
