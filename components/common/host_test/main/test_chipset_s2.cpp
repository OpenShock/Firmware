// Compile-time checks of the ESP32-S2 pin table. Only static_asserts: the rest of the suite is built for another chip.
#include "openshock_board.h"
#undef OPENSHOCK_FW_CHIP_ESP32
#define OPENSHOCK_FW_CHIP_ESP32S2 1

#include <hal/gpio_types.h>

// The linux target's gpio_num_t ends at GPIO39
#define GPIO_NUM_43 43
#define GPIO_NUM_44 44
#define GPIO_NUM_45 45
#define GPIO_NUM_46 46

#include "Chipset.h"

static_assert(OpenShock::IsChipUnsafeGPIO(19) && OpenShock::IsChipUnsafeGPIO(20), "USB D- and D+");
static_assert(CHIP_LATE_UNSAFE_GPIO(19) && CHIP_LATE_UNSAFE_GPIO(20), "a saved one keeps working");
static_assert(CHIP_LATE_UNSAFE_INPUT_GPIO(19) && CHIP_LATE_UNSAFE_INPUT_GPIO(20) && !CHIP_LATE_UNSAFE_INPUT_GPIO(26));
static_assert(!CHIP_LATE_UNSAFE_GPIO(26) && !CHIP_LATE_UNSAFE_GPIO(18));
static_assert(OpenShock::IsChipUnsafeGPIO(0) && OpenShock::IsChipUnsafeGPIO(26) && OpenShock::IsChipUnsafeGPIO(43) && OpenShock::IsChipUnsafeGPIO(46));
static_assert(!OpenShock::IsChipUnsafeGPIO(18) && !OpenShock::IsChipUnsafeGPIO(21) && !OpenShock::IsChipUnsafeGPIO(15));
