#pragma once

#include "estop/EStopManager.h"

// The part of real_estop_manager.cpp the tests use; same signatures as estop/EStopManager.h.
namespace OpenShock::RealEStopManager {
  [[nodiscard]] bool Init();
  bool SetEStopEnabled(bool enabled);
  bool SetEStopPin(gpio_num_t pin);
  bool SetEStopLatching(bool latching);
  bool IsEStopped();
  uint32_t ActivationCount();
  void SoftwareTrigger();
}  // namespace OpenShock::RealEStopManager
