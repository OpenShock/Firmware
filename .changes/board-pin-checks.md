---
kind: fixed
---
Reserve the ESP32-S2 USB pins, ESP32-C3 GPIO11 and the Ethernet clock pin, and validate a board's Ethernet pins

## Release Note
Pins the chip needs are no longer offered for RF or E-Stop

The pin lists no longer offer GPIO19 and GPIO20 on ESP32-S2 hubs, which carry the USB connection, or GPIO11 on ESP32-C3 hubs, which can power the flash. A hub already set to one of these pins has to be moved to another one.
