#pragma once

#include "estop/EStopState.h"

#include <hal/gpio_types.h>

#include <cstdint>

namespace OpenShock::EStopManager {
  /// @brief Brings back an E-Stop that was active before the restart (the latch in estop/EStopConfig.h; one that can't be
  ///        read counts as active) and starts sampling the input. Call it before anything can transmit.
  ///
  /// While the input is sampled, every activation and clear is stored as soon as it is in effect. A latch found with
  /// the E-Stop disabled stays active: enable the E-Stop and clear it with the button, or reset the hub.
  [[nodiscard]] bool Init();
  // Both apply the change to the running E-Stop and then persist it to the config (like CommandHandler::SetRfTxPin),
  // so callers don't have to keep the two in sync. They refuse while the E-Stop is active.
  bool SetEStopEnabled(bool enabled);
  bool SetEStopPin(gpio_num_t pin);
  bool IsEStopped();
  /// @brief Whether the E-Stop is still active after a restart if it is active now: it is not, or its latch is stored.
  ///        False for a software trigger on a hub without an E-Stop input: that one lasts until a restart.
  [[nodiscard]] bool RestartKeepsEStop();
  /// @brief Blocks until RestartKeepsEStop(). For restarts the firmware makes by itself, which must never release an
  ///        E-Stop: call it right before restarting, without the config write lock (the latch is stored under it).
  void WaitUntilRestartSafe();
  int64_t LastEStopped();

  void SoftwareTrigger();
}  // namespace OpenShock::EStopManager
