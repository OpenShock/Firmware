// Compile-time checks of Chipset.h's reserved pins, built once per supported chip with that chip's own GPIO
// capabilities (see CMakeLists.txt). Never linked: each build of Chipset.h defines the same inline functions differently.
#include "openshock_board.h"

// Everything but the chip stays the host test board.
#undef OPENSHOCK_FW_CHIP_ESP32
#if defined(OPENSHOCK_TEST_esp32)
#define OPENSHOCK_FW_CHIP_ESP32 1
#elif defined(OPENSHOCK_TEST_esp32s2)
#define OPENSHOCK_FW_CHIP_ESP32S2 1
#elif defined(OPENSHOCK_TEST_esp32s3)
#define OPENSHOCK_FW_CHIP_ESP32S3 1
#elif defined(OPENSHOCK_TEST_esp32c3)
#define OPENSHOCK_FW_CHIP_ESP32C3 1
#else
#error "No chip selected"
#endif

#include "Chipset.h"

#include <initializer_list>

using namespace OpenShock;

namespace {
  // Of the chip's GPIO numbers, Chipset.h reserves exactly these.
  consteval bool ReservesExactly(std::initializer_list<int> pins)
  {
    for (int8_t pin = 0; pin < GPIO_NUM_MAX; pin++) {
      bool expected = false;
      for (int p : pins) expected |= p == pin;
      if (IsChipUnsafeGPIO(pin) != expected) return false;
    }
    return true;
  }
}  // namespace

#if defined(OPENSHOCK_TEST_esp32)
static_assert(GPIO_NUM_MAX == 40);
static_assert(ReservesExactly({0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 15, 16, 17}));
static_assert(IsValidEthernetPhyPin(12) && IsValidEthernetPhyPin(23));
#elif defined(OPENSHOCK_TEST_esp32s2)
static_assert(GPIO_NUM_MAX == 47);
static_assert(IsChipUnsafeGPIO(19) && IsChipUnsafeGPIO(20), "native USB D-/D+");
static_assert(ReservesExactly({0, 19, 20, 26, 27, 28, 29, 30, 31, 32, 43, 44, 45, 46}));
static_assert(!IsValidEthernetPhyPin(12), "no EMAC");
#elif defined(OPENSHOCK_TEST_esp32s3)
static_assert(GPIO_NUM_MAX == 49);
static_assert(ReservesExactly({0, 3, 19, 20, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 43, 44, 45, 46}));
static_assert(!IsValidEthernetPhyPin(12), "no EMAC");
#elif defined(OPENSHOCK_TEST_esp32c3)
static_assert(GPIO_NUM_MAX == 22);
static_assert(IsChipUnsafeGPIO(11), "VDD_SPI");
static_assert(ReservesExactly({2, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21}));
static_assert(!IsValidEthernetPhyPin(10), "no EMAC");
#endif
