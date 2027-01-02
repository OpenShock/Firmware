---
kind: fixed
---
Limit ESP32-C3 SuperMini WiFi transmit power to 10 dBm

## Release Note
The setup network is now visible on affected ESP32-C3 SuperMini boards

The ESP32-C3 SuperMini now limits WiFi transmit power to 10 dBm instead of 20 dBm. This can reduce WiFi range during setup and when connecting to a router. The 433 MHz transmitter is unaffected.
