// CommandHandler::Init() runs once per process, so booting with the RF pin on the LED pin needs a copy of its own.
#define CommandHandler CommandHandlerOnLedPin
#include "../../src/CommandHandler.cpp"

#include "init_conflicts.h"

gpio_num_t InitRfOnLedPin()
{
  return CommandHandlerOnLedPin::Init() && CommandHandlerOnLedPin::Ok() ? CommandHandlerOnLedPin::GetRfTxPin() : GPIO_NUM_NC;
}
