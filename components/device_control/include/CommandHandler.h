#pragma once

#include "enums/SetGPIOResultCode.h"
#include "enums/ShockerCommandType.h"
#include "enums/ShockerModelType.h"

#include <hal/gpio_types.h>

#include <cstdint>

// TODO: This is horrible architecture. Fix it.

namespace OpenShock::CommandHandler {
  /// @brief False only when the transmitter can't be created on a valid pin. Having no usable TX pin, or being unable to
  ///        save one, leaves RF off (Ok() is false) until SetRfTxPin succeeds.
  [[nodiscard]] bool Init();
  bool Ok();

  gpio_num_t GetRfTxPin();
  gpio_num_t GetLiveRfTxPin();
  SetGPIOResultCode SetRfTxPin(gpio_num_t txPin);

  int GetRfSkewUs();
  bool SetRfSkewUs(int skewUs);

  bool SetKeepAliveEnabled(bool enabled);

  bool HandleCommand(ShockerModelType shockerModel, uint16_t shockerId, ShockerCommandType type, uint8_t intensity, uint16_t durationMs);
  // All members of an incoming list share the activation count captured at dispatch.
  bool HandleCommand(ShockerModelType shockerModel, uint16_t shockerId, ShockerCommandType type, uint8_t intensity, uint16_t durationMs, uint32_t estopCount);
}  // namespace OpenShock::CommandHandler
