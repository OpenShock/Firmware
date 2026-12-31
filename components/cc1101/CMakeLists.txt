# Optional TI CC1101 sub-GHz SPI transceiver driver (433.92 MHz OOK async TX).
# Compiles to an empty translation unit when CONFIG_OPENSHOCK_CC1101_ENABLE is disabled.
idf_component_register(
  SRCS          "src/CC1101Driver.cpp"
  INCLUDE_DIRS  "include"
  REQUIRES      common esp_hal_gpio
  PRIV_REQUIRES esp_driver_gpio esp_driver_spi freertos logging temporal
)
