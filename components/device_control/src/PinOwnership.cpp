#include <freertos/FreeRTOS.h>

#include "PinOwnership.h"

#include "CommandHandler.h"
#include "estop/EStopConfig.h"
#include "PinPolicy.h"
#include "radio/RFConfig.h"

using namespace OpenShock;

static SimpleMutex s_pinMutex = {};

SimpleMutex& PinOwnership::Lock()
{
  return s_pinMutex;
}

PinOwnership::Snapshot PinOwnership::ReadLocked()
{
  return {Config::GetRFConfigTxPin(), Config::GetEStopGpioPin(), CommandHandler::GetLiveRfTxPin(), LiveEStopLocked()};
}

PinOwnership::Snapshot PinOwnership::Read()
{
  ScopedLock lock(&Lock());
  return ReadLocked();
}

PinOwnership::Status PinOwnership::Snapshot::Check(Role role, gpio_num_t pin) const
{
  return CheckPin(*this, role, pin);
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
