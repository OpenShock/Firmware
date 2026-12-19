#include <freertos/FreeRTOS.h>

#include "serial_console/command_handlers/common.h"

#include "Convert.h"
#include "StringHelpers.h"
#include "wifi/WiFiManager.h"

static void handleWiFiCommand(std::string_view arg, bool isAutomated)
{
  if (arg.empty()) {
    SERPR_RESPONSE("WiFi|%s|Running|%s", OpenShock::WiFiManager::IsRadioEnabled() ? "true" : "false", OpenShock::WiFiManager::IsRadioRunning() ? "true" : "false");
    return;
  }

  auto enabled = OpenShock::Convert::ToBool(OpenShock::StringTrim(arg));
  if (!enabled) {
    SERPR_ERROR("Invalid argument (not a boolean)");
    return;
  }

  // Not a saved setting: the radio is on again after a restart
  OpenShock::WiFiManager::SetRadioEnabled(*enabled);
  SERPR_SUCCESS("WiFi requested: %s", *enabled ? "enabled" : "disabled until restart");
}

OpenShock::SerialCmds::CommandGroup OpenShock::SerialCmds::CommandHandlers::WiFiHandler()
{
  auto group = OpenShock::SerialCmds::CommandGroup("wifi");

  group.addCommand("Get the requested and running WiFi radio states", handleWiFiCommand);

  auto& setCommand
    = group.addCommand("Turn the WiFi radio off or on until the next restart (not saved). Off also closes the captive portal's access point and the server connection, so the hub only takes commands over serial, e.g. rftransmit.", handleWiFiCommand);
  setCommand.addArgument("enabled", "must be a boolean", "false");

  return group;
}
