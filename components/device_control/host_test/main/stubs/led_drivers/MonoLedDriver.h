#pragma once

#include "led_drivers/FakeLedDriver.h"

namespace OpenShock {
  struct MonoLedState {
    bool level;
    uint32_t duration;
  };

  class MonoLedDriver : public FakeLedDriver<MonoLedState> {
  public:
    using State = MonoLedState;
    using FakeLedDriver::FakeLedDriver;
  };
}  // namespace OpenShock
