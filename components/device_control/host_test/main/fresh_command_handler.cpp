// Compiles CommandHandler.cpp a second time as OpenShock::FreshCommandHandler. Init() runs once per boot, and the other
// tests share the one CommandHandler; this copy can be put back to how it is before Init().
#define CommandHandler FreshCommandHandler
#include "../../src/CommandHandler.cpp"

#include "fresh_command_handler.h"

void OpenShock::FreshCommandHandler::SimulateRestart()
{
  internalSetKeepAliveEnabled(false);
  DestroyTransmitter();
  s_initialized = false;
}

OpenShock::SetGPIOResultCode OpenShock::FreshCommandHandler::MoveWhileSending(gpio_num_t pin)
{
  auto sender = GetTransmitter();
  return SetRfTxPin(pin);
}
