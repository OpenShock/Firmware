#include <freertos/FreeRTOS.h>

#include "LanConfig.h"
#include "serial_console/command_handlers/common.h"

using namespace OpenShock;

static void handleLan(std::string_view arg, bool)
{
  if (arg.empty()) {
    SERPR_RESPONSE("Lan|%s", Config::GetLanConfig().apiKeyEnabled ? "enabled" : "disabled");
    return;
  }
  if (arg == "off") {
    SerialCmds::ReportSavedAndRestart(Config::SetLanConfig({}));
    return;
  }
  if (arg.size() != 64) {
    SERPR_ERROR("Expected off or a 64-digit hex key");
    return;
  }
  SerialCmds::ReportSavedAndRestart(Config::SetLanConfig({true, arg}));
}

SerialCmds::CommandGroup SerialCmds::CommandHandlers::LanHandler()
{
  CommandGroup group("lan");
  group.addCommand("Read LAN API state without exposing the key.", handleLan);
  auto& set = group.addCommand("Disable or provision the LAN API and restart.", handleLan);
  set.addArgument("key", "off or 64 random hex digits", "off");
  return group;
}
