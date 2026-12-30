#include "serial_console/command_handlers/common.h"

#include "visual/VisualStateManager.h"

static void handleSerialLedTestCommand(std::string_view arg, bool isAutomated)
{
  (void)arg;
  (void)isAutomated;

  if (!OpenShock::VisualStateManager::HasAnyLed()) {
    SERPR_ERROR("This board has no status LED");
    return;
  }

  SERPR_RESPONSE("LedTest|Starting LED test (~30s)...");

  OpenShock::VisualStateManager::RunLedTest();

  SERPR_SUCCESS("LedTest|Complete");
}

OpenShock::SerialCmds::CommandGroup OpenShock::SerialCmds::CommandHandlers::LedTestHandler()
{
  auto group = OpenShock::SerialCmds::CommandGroup("ledtest");

  group.addCommand("Cycle through all LED patterns for visual verification", handleSerialLedTestCommand);

  return group;
}
