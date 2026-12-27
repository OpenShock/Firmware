#pragma once

#include "led_drivers/FakeLed.h"

#include <hal/gpio_types.h>

namespace OpenShock {
  class MonoLedDriver {
  public:
    struct State {
      bool level;
      uint32_t duration;
    };
    MonoLedDriver(gpio_num_t, uint8_t) { }
    bool IsValid() const { return true; }
    void SetBrightness(uint8_t brightness) { FakeMono.brightness = brightness; }
    void Sleep() { FakeMono.sleep(); }
    template<std::size_t N>
    void SetPattern(const State (&pattern)[N])
    {
      FakeMono.set(pattern, N, pattern[0].duration);
    }
  };
}  // namespace OpenShock
