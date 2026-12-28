#include <freertos/FreeRTOS.h>

#include "PinOwnership.h"

#include "CommandHandler.h"
#include "estop/EStopConfig.h"
#include "PinOwnershipInternal.h"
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
