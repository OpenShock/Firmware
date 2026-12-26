#pragma once

// Which GPIO belongs to what. The RF output, the E-Stop input and the status LEDs each need a pin of their own, but are
// configured separately, so every change of an RF or E-Stop pin goes through here.

#include "BoardDescriptor.h"
#include "CommandHandler.h"
#include "estop/EStopConfig.h"
#include "radio/RFConfig.h"
#include "SimpleMutex.h"

#include <hal/gpio_types.h>

namespace OpenShock::PinOwnership {
  /// @brief Held from checking a pin until the change is live and saved, by whoever changes the RF or E-Stop pin, so two
  ///        changes can't both find the same pin free. Taken before any other device_control lock.
  inline SimpleMutex g_mutex;

  /// @brief Whether a status LED of this board is on `pin`.
  inline bool IsLedPin(gpio_num_t pin)
  {
    const BoardDescriptor& board = Board::Get();
    return pin != GPIO_NUM_NC && (pin == board.ledGpio || pin == board.ws2812bGpio);
  }

  /// @brief Whether the RF output is on `pin`, live or in config (they differ while Init had to avoid a conflict).
  inline bool IsRfPin(gpio_num_t pin)
  {
    return pin != GPIO_NUM_NC && (pin == CommandHandler::GetRfTxPin() || pin == Config::GetRFConfigTxPin());
  }

  /// @brief Whether `pin` is the E-Stop's. Counts while the E-Stop is disabled too, so enabling it later can't collide.
  inline bool IsEStopPin(gpio_num_t pin)
  {
    return pin != GPIO_NUM_NC && pin == Config::GetEStopGpioPin();
  }
}  // namespace OpenShock::PinOwnership
