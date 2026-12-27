#pragma once

#include "led_drivers/FakeLed.h"

#include <hal/gpio_types.h>

namespace OpenShock {
  class RgbLedDriver {
  public:
    struct RGBState {
      uint8_t red, green, blue;
      uint32_t duration;
    };
    struct RGBState16 {
      uint16_t red, green, blue;
      uint32_t duration;
    };
    RgbLedDriver(gpio_num_t, uint16_t) { }
    bool IsValid() const { return true; }
    void SetBrightness(uint8_t brightness) { FakeRgb.brightness = brightness * 257; }
    void SetBrightness16(uint16_t brightness) { FakeRgb.brightness = brightness; }
    void Sleep() { FakeRgb.sleep(); }
    template<typename State, std::size_t N>
    void SetPattern(const State (&pattern)[N])
    {
      FakeRgb.set(pattern, N, pattern[0].duration);
      FakeRgb.color[0] = pattern[0].red;
      FakeRgb.color[1] = pattern[0].green;
      FakeRgb.color[2] = pattern[0].blue;
    }
  };
}  // namespace OpenShock
