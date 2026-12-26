#pragma once

#include "led_drivers/FakeLedDriver.h"

namespace OpenShock {
  struct RgbLedState {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
    uint32_t duration;
  };

  class RgbLedDriver : public FakeLedDriver<RgbLedState> {
  public:
    using RGBState = RgbLedState;
    using FakeLedDriver::FakeLedDriver;
  };
}  // namespace OpenShock
