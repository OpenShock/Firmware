#pragma once

#include "BoardDescriptor.h"
#include "OpenShock.h"

#include <hal/gpio_types.h>  // gpio_num_t, GPIO_IS_VALID_*: the types only, no driver

#include <bitset>
#include <limits>
#include <vector>

// The following chipsets are supported by the OpenShock firmware.
// To find documentation for a specific chipset, see the docs link.
// You need to navigate to the datasheets pin's section, the unsafe pins are usually listed under the "Strapping Pins" section.
// We want to avoid using these pins as they are used for boot mode and SDIO slave timing selection, and its easy to encounter issues if we use them.
#pragma region Chipset Definitions
// ESP8266EX
//
// Chips: ESP8266EX
//
// Docs: https://www.espressif.com/sites/default/files/documentation/0a-esp8266ex_datasheet_en.pdf
#ifdef OPENSHOCK_FW_CHIP_ESP8266EX
#define OPENSHOCK_FW_CHIP_DEFINED
// GPIO3, GPIO1 is used for UART0 RXD/TXD.
// GPIO0, GPIO2, and GPIO15 are used for boot mode and SDIO slave timing selection.
#define CHIP_UNSAFE_GPIO(pin) ((pin) == GPIO_NUM_0 || (pin) == GPIO_NUM_1 || (pin) == GPIO_NUM_2 || (pin) == GPIO_NUM_3 || (pin) == GPIO_NUM_15)
#endif

// ESP8285
//
// Chips: ESP8285N08, ESP8285H16
//
// Docs: https://www.espressif.com/sites/default/files/documentation/0a-esp8285_datasheet_en.pdf
#ifdef OPENSHOCK_FW_CHIP_ESP8285
#define OPENSHOCK_FW_CHIP_DEFINED
// GPIO3, GPIO1 is used for UART0 RXD/TXD.
// GPIO0, GPIO2, and GPIO15 are used for boot mode and SDIO slave timing selection.
#define CHIP_UNSAFE_GPIO(pin) ((pin) == GPIO_NUM_0 || (pin) == GPIO_NUM_1 || (pin) == GPIO_NUM_2 || (pin) == GPIO_NUM_3 || (pin) == GPIO_NUM_15)
#endif

// ESP8684
//
// Chips: ESP8684H1, ESP8684H2, ESP8684H4
//
// Docs: https://www.espressif.com/sites/default/files/documentation/esp8684_datasheet_en.pdf
// Docs: https://www.espressif.com/sites/default/files/documentation/esp8684_technical_reference_manual_en.pdf#bootctrl
#ifdef OPENSHOCK_FW_CHIP_ESP8684
#define OPENSHOCK_FW_CHIP_DEFINED
// GPIO3, GPIO1 is used for UART0 RXD/TXD.
// GPIO8, GPIO9 are strapping pins used to control the boot mode adn ROM code printing
#define CHIP_UNSAFE_GPIO(pin) ((pin) == GPIO_NUM_1 || (pin) == GPIO_NUM_3 || (pin) == GPIO_NUM_8 || (pin) == GPIO_NUM_9)
#endif

// ESP8685
//
// Chips: ESP8685H2, ESP8685H4
//
// Docs: https://www.espressif.com/sites/default/files/documentation/esp8685_datasheet_en.pdf
#ifdef OPENSHOCK_FW_CHIP_ESP8685
#define OPENSHOCK_FW_CHIP_DEFINED
// GPIO20, GPIO21 is used for UART0 RXD/TXD.
// GPIO2, GPIO8, GPIO9 are strapping pins.
#define CHIP_UNSAFE_GPIO(pin) ((pin) == GPIO_NUM_2 || (pin) == GPIO_NUM_8 || (pin) == GPIO_NUM_9 || (pin) == GPIO_NUM_20 || (pin) == GPIO_NUM_21)
#endif

// ESP32
//
// Chips: ESP32-D0WD-V3, ESP32-D0WDR2-V3, ESP32-U4WDH, ESP32-S0WD, ESP32-D0WD, ESP32-D0WDQ6, ESP32-D0WDQ6-V3
//
// Docs: https://www.espressif.com/sites/default/files/documentation/esp32_datasheet_en.pdf
#ifdef OPENSHOCK_FW_CHIP_ESP32
#define OPENSHOCK_FW_CHIP_DEFINED

// GPIO1, GPIO3 is used for UART0 RXD/TXD.
// GPIO0, GPIO2 is used to control the boot mode of the chip.
// GPIO5, GPIO15 is used for SDIO slave timing selection.
// GPIO12 (MTDI) selects the flash voltage at boot; an external pull-up selects 1.8 V and the board won't boot.
// GPIO6, GPIO7, GPIO8, GPIO9, GPIO10, GPIO11, GPIO16, GPIO17 is used for SPI flash connection (GPIO10 as SD_DATA3 in QIO mode). (DO NOT TOUCH)
//
// See: ESP32 Series Datasheet Version 4.3 Section 2.2 Pin Overview
// See: ESP32 Series Datasheet Version 4.3 Section 2.4 Strapping Pins
#define CHIP_UNSAFE_GPIO(pin)                                                                                                                                                                                                                                  \
  ((pin) == GPIO_NUM_1 || (pin) == GPIO_NUM_3 || (pin) == GPIO_NUM_0 || (pin) == GPIO_NUM_2 || (pin) == GPIO_NUM_5 || (pin) == GPIO_NUM_15 || (pin) == GPIO_NUM_12 || (pin) == GPIO_NUM_6 || (pin) == GPIO_NUM_7 || (pin) == GPIO_NUM_8 || (pin) == GPIO_NUM_9 \
   || (pin) == GPIO_NUM_10 || (pin) == GPIO_NUM_11 || (pin) == GPIO_NUM_16 || (pin) == GPIO_NUM_17)
#define CHIP_LATE_UNSAFE_INPUT_GPIO(pin) ((pin) == GPIO_NUM_10 || (pin) == GPIO_NUM_12)
#endif

// ESP32-PICO-D4
//
// Chips: ESP32-PICO-D4
//
// Docs: https://www.espressif.com/sites/default/files/documentation/esp32-pico_series_datasheet_en.pdf (Section 2.1.2 - 2.1.3 Pin Description and Pin Mapping between ESP and Flash/PSRAM)
#ifdef OPENSHOCK_FW_CHIP_ESP32PICOD4
#define OPENSHOCK_FW_CHIP_DEFINED
// GPIO3, GPIO1 is used for UART0 RXD/TXD.
// GPIO6, GPIO7, GPIO8, GPIO9, GPIO10, GPIO11, GPIO16, GPIO17 are used for the embedded SPI flash connection. (DO NOT TOUCH)
// (The datasheet lists these by package pin number, 25/27/29-33, not GPIO number.)
// GPIO12, GPIO0, GPIO2, GPIO15, and GPIO5 are used for boot mode and SDIO slave timing selection.
#define CHIP_UNSAFE_GPIO(pin)                                                                                                                                                                                                             \
  ((pin) == GPIO_NUM_3 || (pin) == GPIO_NUM_1 || (pin) == GPIO_NUM_6 || (pin) == GPIO_NUM_7 || (pin) == GPIO_NUM_8 || (pin) == GPIO_NUM_9 || (pin) == GPIO_NUM_10 || (pin) == GPIO_NUM_11 || (pin) == GPIO_NUM_16 || (pin) == GPIO_NUM_17 \
   || (pin) == GPIO_NUM_12 || (pin) == GPIO_NUM_0 || (pin) == GPIO_NUM_2 || (pin) == GPIO_NUM_15 || (pin) == GPIO_NUM_5)
#endif

// ESP32-PICO-V3
//
// Chips:, ESP32-PICO-V3, ESP32-PICO-V3-02
//
// Docs: https://www.espressif.com/sites/default/files/documentation/esp32-pico_series_datasheet_en.pdf
#ifdef OPENSHOCK_FW_CHIP_ESP32PICOV3
#define OPENSHOCK_FW_CHIP_DEFINED
// GPIO3, GPIO1 is used for UART0 RXD/TXD.
// GPIO6, GPIO11, GPIO9, GPIO10 is used for SPI flash connection. (DO NOT TOUCH)
// GPIO12, GPIO0, GPIO2, GPIO15, and GPIO5 are used for boot mode and SDIO slave timing selection.
#define CHIP_UNSAFE_GPIO(pin)                                                                                                                                                                                                             \
  ((pin) == GPIO_NUM_3 || (pin) == GPIO_NUM_1 || (pin) == GPIO_NUM_6 || (pin) == GPIO_NUM_11 || (pin) == GPIO_NUM_9 || (pin) == GPIO_NUM_10 || (pin) == GPIO_NUM_12 || (pin) == GPIO_NUM_0 || (pin) == GPIO_NUM_2 || (pin) == GPIO_NUM_15 \
   || (pin) == GPIO_NUM_5)
#endif

// ESP32-S2
//
// Chips: ESP32-S2, ESP32-S2FH2, ESP32-S2FH4, ESP32-S2FN4R2, ESP32-S2R2
//
// Docs: https://www.espressif.com/sites/default/files/documentation/esp32-s2_datasheet_en.pdf
#ifdef OPENSHOCK_FW_CHIP_ESP32S2
#define OPENSHOCK_FW_CHIP_DEFINED
// GPIO44, GPIO43 is used for UART0 RXD/TXD.
// GPIO19, GPIO20 is used for USB (D-, D+), the only console on boards without a USB-UART chip.
// GPIO29, GPIO26, GPIO32, GPIO31, GPIO30, GPIO28, GPIO27 is used for SPI flash connection. (DO NOT TOUCH)
// GPIO0, GPIO45, GPIO46 is strapping pins used to control the boot mode and misc. functions.
#define CHIP_UNSAFE_GPIO(pin)                                                                                                                                                                                                                  \
  ((pin) == GPIO_NUM_44 || (pin) == GPIO_NUM_43 || (pin) == GPIO_NUM_29 || (pin) == GPIO_NUM_26 || (pin) == GPIO_NUM_32 || (pin) == GPIO_NUM_31 || (pin) == GPIO_NUM_30 || (pin) == GPIO_NUM_28 || (pin) == GPIO_NUM_27 || (pin) == GPIO_NUM_0 \
   || (pin) == GPIO_NUM_45 || (pin) == GPIO_NUM_46 || (pin) == GPIO_NUM_19 || (pin) == GPIO_NUM_20)
#define CHIP_LATE_UNSAFE_GPIO(pin) ((pin) == GPIO_NUM_19 || (pin) == GPIO_NUM_20)
#endif

// ESP32-S3
//
// Chips: ESP32-S3, ESP32-S3FN8, ESP32-S3R2, ESP32-S3R8, ESP32-S3R8V, ESP32-S3R16V, ESP32-S3FH4R2
//
// Docs: https://www.espressif.com/sites/default/files/documentation/esp32-s3_datasheet_en.pdf
#ifdef OPENSHOCK_FW_CHIP_ESP32S3
#define OPENSHOCK_FW_CHIP_DEFINED
// GPIO44, GPIO43 is used for UART0 RXD/TXD.
// GPIO19, GPIO20 is used for USB serial, flashing, and debugging.
// GPIO30, GPIO29, GPIO26, GPIO32, GPIO31, GPIO28, GPIO27, GPIO33, GPIO34, GPIO35, GPIO36, GPIO37 is used for SPI flash connection. (DO NOT TOUCH)
// GPIO0, GPIO3, GPIO45, GPIO46 is strapping pins used to control the boot mode and misc. functions.
#define CHIP_UNSAFE_GPIO(pin)                                                                                                                                                                                                                   \
  ((pin) == GPIO_NUM_44 || (pin) == GPIO_NUM_43 || (pin) == GPIO_NUM_19 || (pin) == GPIO_NUM_20 || (pin) == GPIO_NUM_30 || (pin) == GPIO_NUM_29 || (pin) == GPIO_NUM_26 || (pin) == GPIO_NUM_32 || (pin) == GPIO_NUM_31 || (pin) == GPIO_NUM_28 \
   || (pin) == GPIO_NUM_27 || (pin) == GPIO_NUM_33 || (pin) == GPIO_NUM_34 || (pin) == GPIO_NUM_35 || (pin) == GPIO_NUM_36 || (pin) == GPIO_NUM_37 || (pin) == GPIO_NUM_0 || (pin) == GPIO_NUM_3 || (pin) == GPIO_NUM_45 || (pin) == GPIO_NUM_46)
#endif

// ESP32-S3-PICO-1
//
// Chips: ESP32-S3-PICO-1-N8R2, ESP32-S3-PICO-1-N8R8
//
// Docs: https://www.espressif.com/sites/default/files/documentation/esp32-s3-pico-1_datasheet_en.pdf
#ifdef OPENSHOCK_FW_CHIP_ESP32S3PICO1
#define OPENSHOCK_FW_CHIP_DEFINED
#error "ESP32-S3-PICO-1 is not supported yet."
#endif

// ESP32-C3
//
// Chips: ESP32-C3, ESP32-C3FN4, ESP32-C3FH4, ESP32-C3FH4AZ
//
// Docs: https://www.espressif.com/sites/default/files/documentation/esp32-c3_datasheet_en.pdf
#ifdef OPENSHOCK_FW_CHIP_ESP32C3
#define OPENSHOCK_FW_CHIP_DEFINED
// GPIO20, GPIO21 is used for UART0 RXD/TXD.
// GPIO18, GPIO19, GPIO4, GPIO5, GPIO6, GPIO7 is used for USB serial, flashing, and debugging.
// GPIO12, GPIO13, GPIO14, GPIO15, GPIO16, GPIO17 is used for SPI flash connection. (DO NOT TOUCH)
// GPIO11 is VDD_SPI, which can supply the flash; it is no regular GPIO in that role.
// GPIO2, GPIO8, GPIO9 is strapping pins used to control the boot mode and misc. functions.
#define CHIP_UNSAFE_GPIO(pin)                                                                                                                                                                                                               \
  ((pin) == GPIO_NUM_20 || (pin) == GPIO_NUM_21 || (pin) == GPIO_NUM_18 || (pin) == GPIO_NUM_19 || (pin) == GPIO_NUM_4 || (pin) == GPIO_NUM_5 || (pin) == GPIO_NUM_6 || (pin) == GPIO_NUM_7 || (pin) == GPIO_NUM_12 || (pin) == GPIO_NUM_13 \
   || (pin) == GPIO_NUM_14 || (pin) == GPIO_NUM_15 || (pin) == GPIO_NUM_16 || (pin) == GPIO_NUM_17 || (pin) == GPIO_NUM_2 || (pin) == GPIO_NUM_8 || (pin) == GPIO_NUM_9 || (pin) == GPIO_NUM_11)
#define CHIP_LATE_UNSAFE_GPIO(pin) ((pin) == GPIO_NUM_11)
#endif

// ESP32-C6
//
// Chips: ESP32-C6, ESP32-C6FH4
//
// Docs: https://www.espressif.com/sites/default/files/documentation/esp32-c6_datasheet_en.pdf
#ifdef OPENSHOCK_FW_CHIP_ESP32C6
#define OPENSHOCK_FW_CHIP_DEFINED
#error "ESP32-C6 is not supported yet."
#endif

#ifndef OPENSHOCK_FW_CHIP_DEFINED
#error "Selected chipset is misspelled or not supported by OpenShock."
#endif

// Unsafe pins that releases before 1.9 still offered, so a hub may have one saved. They can no longer be picked, but a
// saved one keeps working: dropping it would disable the hub's E-Stop or move its RF output in an update.
#ifndef CHIP_LATE_UNSAFE_GPIO
#define CHIP_LATE_UNSAFE_GPIO(pin) false
#endif

// The same for a saved input (the E-Stop) alone. On the ESP32 it covers pins that a saved RF output does move off.
#ifndef CHIP_LATE_UNSAFE_INPUT_GPIO
#define CHIP_LATE_UNSAFE_INPUT_GPIO(pin) CHIP_LATE_UNSAFE_GPIO(pin)
#endif

#pragma endregion

// Board-specific bypasses of the chip-unsafe pins above are no longer compiled in per
// board: they come from the board descriptor (BoardDescriptor::gpioBypassMask, the
// OPENSHOCK_GPIO_BYPASS line of boards/<board>.defaults), so one build serves every
// board on the chip. The pins are still unsafe; the board just wires them up anyway.

namespace OpenShock {
  /// @brief Whether the chip itself reserves this pin (strapping, flash, UART0, USB); see the table above.
  constexpr bool IsChipUnsafeGPIO(int8_t pin)
  {
    return CHIP_UNSAFE_GPIO(pin);
  }

  // Not constexpr: the board's bypass list comes from the descriptor stamped into the image.
  inline bool IsValidGPIOPin(int8_t pin)
  {
    if (pin == OPENSHOCK_GPIO_INVALID) {
      return false;
    }

    if (pin >= GPIO_NUM_MAX) {
      return false;
    }

    if (!GPIO_IS_VALID_GPIO(pin)) {
      return false;
    }

    if (Board::IsBypassedGPIO(pin)) {
      return true;
    }

    if (IsChipUnsafeGPIO(pin)) {
      return false;
    }

    return true;
  }
  inline bool IsValidInputPin(int8_t pin)
  {
    return IsValidGPIOPin(pin);
  }
  inline bool IsValidOutputPin(int8_t pin)
  {
    if (!IsValidGPIOPin(pin)) {
      return false;
    }

    if (!GPIO_IS_VALID_OUTPUT_GPIO(pin)) {
      return false;
    }

    return true;
  }

  /// @brief Like IsValidInputPin(), but for a pin that comes from the hub's saved settings (see CHIP_LATE_UNSAFE_INPUT_GPIO).
  inline bool IsValidSavedInputPin(int8_t pin)
  {
    return IsValidInputPin(pin) || (CHIP_LATE_UNSAFE_INPUT_GPIO(pin) && GPIO_IS_VALID_GPIO(pin));
  }
  /// @brief Like IsValidOutputPin(), but for a pin that comes from the hub's saved settings (see CHIP_LATE_UNSAFE_GPIO).
  inline bool IsValidSavedOutputPin(int8_t pin)
  {
    return IsValidOutputPin(pin) || (CHIP_LATE_UNSAFE_GPIO(pin) && GPIO_IS_VALID_OUTPUT_GPIO(pin));
  }
  /// @brief Whether the pin has an internal pull-up. The input-only pins (GPIO34-39 on the ESP32) have none, and
  ///        gpio_config() doesn't report that: without an external one such an input floats.
  inline bool HasInternalPullUp(int8_t pin)
  {
    return GPIO_IS_VALID_OUTPUT_GPIO(pin);
  }

  static_assert(GPIO_NUM_MAX < std::numeric_limits<int8_t>::max(), "GPIO_NUM_MAX is too large for int8_t.");
  static_assert(GPIO_NUM_MAX <= 64, "BoardDescriptor::gpioBypassMask holds 64 pins.");

  using GPIOPinSet = std::bitset<GPIO_NUM_MAX>;

  inline GPIOPinSet GetValidGPIOPins()
  {
    GPIOPinSet pins;
    for (uint8_t i = 0; i < GPIO_NUM_MAX; i++) {
      if (IsValidGPIOPin(i)) {
        pins.set(i);
      }
    }
    return pins;
  }
  inline std::vector<int8_t> GetValidInputPinsVector()
  {
    std::vector<int8_t> pins;
    pins.reserve(GPIO_NUM_MAX);
    for (int8_t i = GPIO_NUM_NC; i < GPIO_NUM_MAX; i++) {
      if (IsValidInputPin(i)) {
        pins.push_back(i);
      }
    }
    return pins;
  }
  inline std::vector<int8_t> GetValidOutputPinsVector()
  {
    std::vector<int8_t> pins;
    pins.reserve(GPIO_NUM_MAX);
    for (int8_t i = GPIO_NUM_NC; i < GPIO_NUM_MAX; i++) {
      if (IsValidOutputPin(i)) {
        pins.push_back(i);
      }
    }
    return pins;
  }

  /// @brief Checks the running board descriptor against this chip: the chip label matches the build, and every pin
  /// the board declares is either -1 or usable on this chip (given the board's bypasses). Logs each problem.
  ///
  /// Replaces the compile-time static_asserts of the per-board builds. A bad pin is not fatal: every consumer
  /// validates its pin again and falls back to "no pin", so the hub still boots into the captive portal.
  /// @return true when the descriptor is stamped and clean.
  bool ValidateBoardDescriptor();
}  // namespace OpenShock
