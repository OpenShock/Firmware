// CommandHandler::Init() runs once per process, so booting with the RF pin on the E-Stop pin needs a copy of its own.
#define CommandHandler CommandHandlerOnEStopPin
#include "../../src/CommandHandler.cpp"

#include "init_conflicts.h"

gpio_num_t InitRfOnEStopPin()
{
  return CommandHandlerOnEStopPin::Init() && CommandHandlerOnEStopPin::Ok() ? CommandHandlerOnEStopPin::GetRfTxPin() : GPIO_NUM_NC;
}
