#pragma once

// Host-test stub for device_control's estop/EStopConfig.h: the estop section's value and the accessors CommandHandler
// calls, backed by a plain value in host_fakes.cpp (HostFake::EStopCfg) instead of the config framework.
#include <hal/gpio_types.h>

namespace OpenShock::Config {
  struct EStopConfig {
    bool enabled;
    gpio_num_t gpioPin;
    bool latching = false;
  };

  [[nodiscard]] EStopConfig GetEStopConfig();
  bool SetEStopConfig(const EStopConfig& config);
  [[nodiscard]] bool GetEStopEnabled();
  bool SetEStopEnabled(bool enabled);
  [[nodiscard]] gpio_num_t GetEStopGpioPin();
  bool SetEStopGpioPin(gpio_num_t gpioPin);
  [[nodiscard]] bool GetEStopLatching();
  bool SetEStopLatching(bool latching);
}  // namespace OpenShock::Config
