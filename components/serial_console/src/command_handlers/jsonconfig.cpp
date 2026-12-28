#include "serial_console/command_handlers/common.h"

#include "config/Store.h"
#include "PinOwnership.h"

static void handleJsonConfigCommand(std::string_view arg, bool isAutomated)
{
  if (arg.empty()) {
    // Get raw config
    std::string json = OpenShock::Config::GetAsJSON(true);

    SERPR_RESPONSE("JsonConfig|%s", json.c_str());
    return;
  }

  bool saved;
  {
    OpenShock::ScopedLock lock(&OpenShock::PinOwnership::Lock());
    saved = OpenShock::Config::SaveFromJSON(arg);
  }
  OpenShock::SerialCmds::ReportSavedAndRestart(saved);
}

OpenShock::SerialCmds::CommandGroup OpenShock::SerialCmds::CommandHandlers::JsonConfigHandler()
{
  auto group = OpenShock::SerialCmds::CommandGroup("jsonconfig");

  group.addCommand("Get the configuration as JSON", handleJsonConfigCommand);

  auto& setCommand = group.addCommand("Set the configuration from JSON, and restart", handleJsonConfigCommand);
  setCommand.addArgument("json", "must be a valid JSON object", "{ ... }");

  return group;
}
