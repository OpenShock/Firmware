---
kind: added
---
Add optional TI CC1101 433.92 MHz OOK transceiver support and ESP32-C3 Mini board configs

## Release Note
OpenShock hubs can now drive a TI CC1101 sub-GHz SPI transceiver for 433.92 MHz OOK transmission, alongside new `ESP32-C3-SuperMini-CC1101` and `Wemos-Lolin-C3-Mini-CC1101` board configurations.

The CC1101 driver is disabled by default (`CONFIG_OPENSHOCK_CC1101_ENABLE=n`) so all existing boards and simple 433 MHz transmitters are unaffected. When enabled, the CC1101 is configured over SPI2 in asynchronous serial OOK TX mode and modulated directly through `GDO0` by the existing ESP32 RMT encoders.

- Add standalone `components/cc1101` component (`CC1101Driver` + Kconfig) with manual `CSN` + `CHIP_RDYn` reset/handshake, TI Errata SWRZ020E double-read on `MARCSTATE`, brownout/reset register health verification, automatic `STX`/`SIDLE` transitions in `RFTransmitter` with GDO0 contention-free RMT attach/detach, and a 50 kHz bit-bang SPI diagnostic on detection failure
- Guard `CommandHandler::SetRfTxPin()` and `EStopManager` against claiming configured CC1101 SPI pins
- Add `CONFIG_OPENSHOCK_MONO_LED_ACTIVE_LOW` in `components/led_drivers` for boards with active-low status LEDs
- Add `boards/ESP32-C3-SuperMini-CC1101.defaults` (SPI `4/5/6/7`, `GDO0=3`, E-Stop `1`, active-low LED `8`, 10 dBm max Wi-Fi TX power) and `boards/Wemos-Lolin-C3-Mini-CC1101.defaults` (SPI `6/5/4/10`, `GDO0=3`, E-Stop `1`, WS2812B LED `7`), and regenerate `CMakePresets.json`
