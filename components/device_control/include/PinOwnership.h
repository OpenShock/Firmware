#pragma once

#include "SimpleMutex.h"

#include <hal/gpio_types.h>

namespace OpenShock::PinOwnership {
  /// @brief Held from checking a pin until its new owner is saved, by everything that moves the RF or E-Stop pin, so two
  ///        changes can't both claim the same pin. It also serializes creating and replacing the RF transmitter.
  ///        Lock order: first, before the E-Stop manager's and the transmitter's own locks.
  SimpleMutex& Lock();

  /// @brief Whether the RF output may not use `pin`: it is a board LED or the configured E-Stop input. The E-Stop counts
  ///        even while disabled, so enabling it later can't collide.
  [[nodiscard]] bool IsReservedForRf(gpio_num_t pin);

  /// @brief Whether the E-Stop input may not use `pin`: it is a board LED, or the live or configured RF output.
  [[nodiscard]] bool IsReservedForEStop(gpio_num_t pin);
}  // namespace OpenShock::PinOwnership
