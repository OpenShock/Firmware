#pragma once

#include "enums/SetGPIOResultCode.h"
#include "enums/ShockerCommandType.h"
#include "enums/ShockerModelType.h"

#include <hal/gpio_types.h>

#include <cstdint>

// The part of fresh_command_handler.cpp the tests use; same signatures as CommandHandler.h.
namespace OpenShock::FreshCommandHandler {
  [[nodiscard]] bool Init();
  bool Ok();
  SetGPIOResultCode MoveWhileSending(gpio_num_t pin);
  SetGPIOResultCode SetRfTxPin(gpio_num_t txPin);
  bool HandleCommand(ShockerModelType shockerModel, uint16_t shockerId, ShockerCommandType type, uint8_t intensity, uint16_t durationMs);

  /// @brief Back to the state before Init(). The fake config is kept, as flash would be.
  void SimulateRestart();
}  // namespace OpenShock::FreshCommandHandler
