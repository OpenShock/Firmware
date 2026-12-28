#include "PinPolicy.h"

#include "BoardDescriptor.h"
#include "Chipset.h"

using namespace OpenShock;

// Shared by runtime snapshots and staged imports. Never narrow a caller's
// gpio_num_t until it is known to fit the chip's pin range.
PinOwnership::Status PinOwnership::Snapshot::Check(Role role, gpio_num_t pin) const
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
  if (role != Role::EStop && (pin == savedEStop || pin == liveEStop)) {
    return Status::EStop;
  }
  if (role != Role::RfTx && (pin == savedRf || pin == liveRf)) {
    return Status::RfTx;
  }
  // Input-only GPIOs need an external pull-up. Preserve existing wiring.
  if (role == Role::EStop && !GPIO_IS_VALID_OUTPUT_GPIO(pin) && pin != board.estopGpio && pin != liveEStop) {
    return Status::NoPullUp;
  }
  return Status::Available;
}

PinOwnership::Status PinOwnership::Snapshot::CheckEStopAtBoot() const
{
  auto boot    = *this;
  boot.savedRf = GPIO_NUM_NC;
  return boot.Check(Role::EStop, savedEStop);
}

std::vector<int8_t> PinOwnership::Snapshot::AvailablePins(Role role) const
{
  std::vector<int8_t> pins;
  pins.reserve(GPIO_NUM_MAX);
  for (int8_t pin = 0; pin < GPIO_NUM_MAX; ++pin) {
    if (Check(role, static_cast<gpio_num_t>(pin)) == Status::Available) {
      pins.push_back(pin);
    }
  }
  return pins;
}
