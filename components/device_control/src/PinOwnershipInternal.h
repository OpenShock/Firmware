#pragma once

#include <hal/gpio_types.h>

namespace OpenShock::PinOwnership {
  // Only read while holding Lock(). Defined alongside the driver that owns it.
  gpio_num_t LiveEStopLocked();

  // Only during config import validation.
  gpio_num_t StagedRfPin();
}  // namespace OpenShock::PinOwnership
