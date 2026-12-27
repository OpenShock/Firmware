// Compile-time checks of the ESP32-C3 pin table. Only static_asserts: the rest of the suite is built for another chip.
#include "openshock_board.h"
#undef OPENSHOCK_FW_CHIP_ESP32
#define OPENSHOCK_FW_CHIP_ESP32C3 1

#include "Chipset.h"

static_assert(OpenShock::IsChipUnsafeGPIO(11), "VDD_SPI");
static_assert(CHIP_LATE_UNSAFE_GPIO(11), "a saved one keeps working");
static_assert(CHIP_LATE_UNSAFE_INPUT_GPIO(11) && !CHIP_LATE_UNSAFE_INPUT_GPIO(12));
static_assert(!CHIP_LATE_UNSAFE_GPIO(12) && !CHIP_LATE_UNSAFE_GPIO(10));
static_assert(OpenShock::IsChipUnsafeGPIO(18) && OpenShock::IsChipUnsafeGPIO(19) && OpenShock::IsChipUnsafeGPIO(17));
static_assert(!OpenShock::IsChipUnsafeGPIO(3) && !OpenShock::IsChipUnsafeGPIO(10));
