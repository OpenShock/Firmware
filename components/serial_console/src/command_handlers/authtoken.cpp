#include <freertos/FreeRTOS.h>

#include "serial_console/command_handlers/common.h"

#include "BackendConfig.h"
#include "GatewayConnectionManager.h"
#include "http/JsonAPI.h"

#include <string>
#include <utility>

static void handleAuthtokenCommand(std::string_view arg, bool isAutomated)
{
  if (arg.empty()) {
    SERPR_RESPONSE("AuthToken|%s", OpenShock::Config::GetBackendAuthToken().c_str());
    return;
  }

  // The token is checked with, and saved for, the domain configured now
  const OpenShock::Config::BackendConfig current = OpenShock::Config::GetBackendConfig();
  OpenShock::Config::BackendConfig candidate(current.domain, arg);

  auto apiResponse = OpenShock::HTTP::JsonAPI::GetHubInfo(candidate);
  if (apiResponse.code == 401) {
    SERPR_ERROR("Invalid auth token, refusing to save it!");
    return;
  }

  // If we have some other kind of request fault just set it anyway, we probably arent connected to a network

  const auto result = OpenShock::GatewayConnectionManager::SetAuthToken(current, std::move(candidate.authToken));
  if (result == OpenShock::Config::BackendTokenUpdate::Superseded) {
    SERPR_ERROR("The backend domain or auth token changed while the new token was being checked, nothing was saved");
    return;
  }
  OpenShock::SerialCmds::ReportSaved(result == OpenShock::Config::BackendTokenUpdate::Saved);
}

OpenShock::SerialCmds::CommandGroup OpenShock::SerialCmds::CommandHandlers::AuthTokenHandler()
{
  auto group = OpenShock::SerialCmds::CommandGroup("authtoken"sv);

  group.addCommand("Get the backend auth token"sv, handleAuthtokenCommand);

  auto& setCommand = group.addCommand("Set the auth token"sv, handleAuthtokenCommand);
  setCommand.addArgument("token"sv, "must be a string"sv, "mytoken"sv);

  return group;
}
