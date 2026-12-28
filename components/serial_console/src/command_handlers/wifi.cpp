#include <freertos/FreeRTOS.h>

#include "serial_console/command_handlers/common.h"

#include "Convert.h"
#include "StringHelpers.h"
#include "wifi/WiFiManager.h"

static void handleWiFiCommand(std::string_view arg, bool isAutomated)
{
  if (arg.empty()) {
    const auto status = OpenShock::WiFiManager::GetRadioStatus();
    SERPR_RESPONSE("WiFi|%s|Running|%s|Pending|%s", status.enabled ? "true" : "false", status.running ? "true" : "false", status.pending ? "true" : "false");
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

  group.addCommand("Show requested WiFi state, last confirmed driver state and whether a change is pending", handleWiFiCommand);

  auto& setCommand = group.addCommand("Request WiFi on or off until restart. Poll wifi until Pending is false. Off closes the WiFi hotspot and station after any OTA install. Other transports and accepted commands are unaffected.", handleWiFiCommand);
  setCommand.addArgument("enabled", "must be a boolean", "false");

  return group;
}
