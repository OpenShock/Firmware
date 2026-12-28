#pragma once

// The LED pins alone: a board with both LEDs, until a test puts VisualStateManager on another one (visual_fakes.h)
#include <cstdint>

namespace OpenShock {
  struct BoardDescriptor {
    int8_t ledGpio;
    int8_t ws2812bGpio;
  };
  namespace Board {
    inline BoardDescriptor TestBoard {.ledGpio = 2, .ws2812bGpio = 5};
    inline const BoardDescriptor& Get()
    {
      return TestBoard;
    }
  }  // namespace Board
}  // namespace OpenShock
