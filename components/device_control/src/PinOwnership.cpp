#include <freertos/FreeRTOS.h>

#include "PinOwnership.h"

#include "BoardDescriptor.h"
#include "CommandHandler.h"
#include "estop/EStopConfig.h"
#include "radio/RFConfig.h"

using namespace OpenShock;

static SimpleMutex s_pinMutex = {};

static bool isLedPin(gpio_num_t pin)
{
  const auto& board = Board::Get();
  return pin == board.ledGpio || pin == board.ws2812bGpio;
}

SimpleMutex& PinOwnership::Lock()
{
  return s_pinMutex;
}

bool PinOwnership::IsReservedForRf(gpio_num_t pin)
{
  return pin != GPIO_NUM_NC && (isLedPin(pin) || pin == Config::GetEStopGpioPin());
}

bool PinOwnership::IsReservedForEStop(gpio_num_t pin)
{
  return pin != GPIO_NUM_NC && (isLedPin(pin) || pin == CommandHandler::GetRfTxPin() || pin == Config::GetRFConfigTxPin());
}
