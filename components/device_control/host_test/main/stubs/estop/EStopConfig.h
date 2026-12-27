#pragma once

// Host-test stub for device_control's estop/EStopConfig.h: the estop section's value and the accessors CommandHandler
// and EStopManager call, backed by a plain value in host_fakes.cpp (HostFake::EStopCfg) instead of the config framework.
#include <freertos/FreeRTOS.h>
#include <hal/gpio_types.h>

#include <cstdint>

namespace OpenShock::Config {
  struct EStopConfig {
    bool enabled;
    gpio_num_t gpioPin;
  };

  [[nodiscard]] EStopConfig GetEStopConfig();
  [[nodiscard]] gpio_num_t GetEStopGpioPin();
  bool SetEStopEnabled(bool enabled);
  bool SetEStopGpioPin(gpio_num_t gpioPin);

  enum class LatchLoad : uint8_t {
    Released,
    Latched,
    Unreadable,
  };
  [[nodiscard]] LatchLoad LoadEStopLatched();

  enum class LatchSave : uint8_t {
    Saved,
    Busy,
    Failed,
  };
  [[nodiscard]] LatchSave SaveEStopLatched(bool latched, TickType_t timeout = 0);
}  // namespace OpenShock::Config
