#pragma once

#include "estop/EStopState.h"

#include <hal/gpio_types.h>

#include <cstdint>

namespace OpenShock::EStopManager {
  [[nodiscard]] bool Init();
  // These persist the change to the config and apply it to the running E-Stop, so callers don't have to keep the two in
  // sync. When either half fails, both keep the old value. They refuse while the E-Stop is active, and SetEStopPin
  // refuses pins used by the RF output or a board LED.
  bool SetEStopEnabled(bool enabled);
  bool SetEStopPin(gpio_num_t pin);
  bool SetEStopLatching(bool latching);
  bool IsEStopped();
  int64_t LastEStopped();

  /// @brief Changes every time the E-Stop is activated; it never changes back when the E-Stop clears. Work stamped with
  ///        an older value predates an E-Stop and must not run, even if that E-Stop came and went unseen.
  ///
  ///        Read it before IsEStopped(): when that then returns false, the value covers every activation so far.
  uint32_t ActivationCount();

  void SoftwareTrigger();
}  // namespace OpenShock::EStopManager
