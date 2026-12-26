#include "serial_console/command_handlers/common.h"
#include "serial_console/SerialInputHandler.h"

#include "config/Store.h"

#include <esp_system.h>

static void handleFactoryResetCommand(std::string_view arg, bool isAutomated)
{
  (void)arg;

  OS_SERIAL_PRINTLN("Resetting to factory defaults...");
  if (!OpenShock::Config::FactoryReset()) {
    SERPR_ERROR("Factory reset failed, settings may still be stored on the hub");
    return;
  }
  OS_SERIAL_PRINTLN("Restarting...");
  esp_restart();
}

OpenShock::SerialCmds::CommandGroup OpenShock::SerialCmds::CommandHandlers::FactoryResetHandler()
{
  auto group = OpenShock::SerialCmds::CommandGroup("factoryreset");

  group.addCommand("Reset the hub to factory defaults and restart", handleFactoryResetCommand);

  return group;
}
