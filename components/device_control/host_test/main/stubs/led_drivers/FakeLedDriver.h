#pragma once

// Host-test stub for led_drivers: remembers what VisualStateManager asked for instead of playing it.
#include <hal/gpio_types.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace OpenShock {
  template<typename StateT>
  class FakeLedDriver {
  public:
    explicit FakeLedDriver(gpio_num_t) { Instance = this; }

    static inline FakeLedDriver* Instance = nullptr;  // The one VisualStateManager made

    std::vector<StateT> pattern;
    uint8_t brightness = 0;

    bool IsValid() const { return true; }
    void SetBrightness(uint8_t value) { brightness = value; }
    template<std::size_t N>
    void SetPattern(const StateT (&states)[N])
    {
      pattern.assign(states, states + N);
    }
    void ClearPattern() { pattern.clear(); }
  };
}  // namespace OpenShock
