---
kind: added
authors: [FynnleyNeko]
---
Add support for the ESP32-S3 SuperMini

## Release Note
The ESP32-S3 SuperMini is now a supported board

The 433 MHz transmitter goes on GPIO13 by default, next to GND and 3V3. The onboard RGB LED shows the hub's status.

- Add `boards/ESP32-S3-SuperMini.defaults`, which shares its build variant with the OpenShock Core V2
