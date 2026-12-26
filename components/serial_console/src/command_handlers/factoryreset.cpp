#include "serial/Serial.h"
#include "serial_console/command_handlers/common.h"
#include "serial_console/SerialInputHandler.h"

#include "config/Store.h"

#include <esp_system.h>

static void handleFactoryResetCommand(std::string_view arg, bool isAutomated)
{
  (void)arg;

  OS_SERIAL_PRINTLN("Resetting to factory defaults...");
  if (!OpenShock::Config::FactoryReset()) {
    SERPR_ERROR("The factory reset failed; settings may still be on flash. Try again, or erase the flash over USB");
    return;
  }
  OS_SERIAL_PRINTLN("Restarting...");
  OpenShock::Serial::Flush();
  esp_restart();
}

OpenShock::SerialCmds::CommandGroup OpenShock::SerialCmds::CommandHandlers::FactoryResetHandler()
{
  auto group = OpenShock::SerialCmds::CommandGroup("factoryreset"sv);

  group.addCommand("Reset the hub to factory defaults and restart"sv, handleFactoryResetCommand);

  return group;
}
