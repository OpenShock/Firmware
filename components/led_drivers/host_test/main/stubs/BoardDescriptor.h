#pragma once

// A board with both LEDs (the shared test board has none)
#include <cstdint>

namespace OpenShock {
  struct BoardDescriptor {
    int8_t ledGpio;
    int8_t ws2812bGpio;
  };
  namespace Board {
    inline constexpr BoardDescriptor kLedTestBoard {.ledGpio = 2, .ws2812bGpio = 5};
    inline const BoardDescriptor& Get()
    {
      return kLedTestBoard;
    }
  }  // namespace Board
}  // namespace OpenShock
