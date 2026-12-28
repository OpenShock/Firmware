#pragma once

#include "BoardDescriptor.h"
#include "Chipset.h"
#include "PinOwnership.h"

namespace OpenShock::PinOwnership {
  // Shared by runtime snapshots and staged imports. Never narrow a caller's
  // gpio_num_t until it is known to fit the chip's pin range.
  inline Status CheckPin(const Snapshot& pins, Role role, gpio_num_t pin)
  {
    if (pin < 0 || pin >= GPIO_NUM_MAX || !IsValidInputPin(pin)) {
      return Status::Invalid;
    }
    const auto& board = Board::Get();
    if (role != Role::EStop && !IsValidOutputPin(pin)) {
      return Status::Invalid;
    }
    if ((role == Role::MonoLed && pin != board.ledGpio) || (role == Role::RgbLed && pin != board.ws2812bGpio)) {
      return Status::Invalid;
    }
    if (role != Role::MonoLed && pin == board.ledGpio) {
      return Status::MonoLed;
    }
    if (role != Role::RgbLed && pin == board.ws2812bGpio) {
      return Status::RgbLed;
    }
    if (role != Role::EStop && (pin == pins.savedEStop || pin == pins.liveEStop)) {
      return Status::EStop;
    }
    if (role != Role::RfTx && (pin == pins.savedRf || pin == pins.liveRf)) {
      return Status::RfTx;
    }
    // Input-only GPIOs need an external pull-up. Preserve existing wiring.
    if (role == Role::EStop && !GPIO_IS_VALID_OUTPUT_GPIO(pin) && pin != board.estopGpio && pin != pins.liveEStop) {
      return Status::NoPullUp;
    }
    return Status::Available;
  }

  // Only read while holding Lock(). Defined alongside the driver that owns it.
  gpio_num_t LiveEStopLocked();

  // Only during config import validation.
  gpio_num_t StagedRfPin();
}  // namespace OpenShock::PinOwnership
