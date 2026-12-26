#include <freertos/FreeRTOS.h>

#include "http/JsonAPI.h"

const char* const TAG = "JsonAPI";

#include "BackendConfig.h"
#include "Logging.h"
#include "OpenShock.h"
#include "StringHelpers.h"

#include <string>

using namespace OpenShock;

// "https://<domain><path>"
[[nodiscard]] static std::string backendUri(std::string_view domain, std::string_view path)
{
  std::string uri;
  uri.reserve(8 + domain.size() + path.size());
  uri = "https://";
  uri += domain;
  uri += path;
  return uri;
}

HTTP::Response<Serialization::JsonAPI::AccountLinkResponse> HTTP::JsonAPI::LinkAccount(std::string_view domain, std::string_view accountLinkCode)
{
  const std::string uri = backendUri(domain, std::string("/1/device/pair/") + std::string(accountLinkCode));

  return HTTP::GetJSON<Serialization::JsonAPI::AccountLinkResponse>(
    uri,
    {
      {"Accept", "application/json"}
  },
    Serialization::JsonAPI::ParseAccountLinkJsonResponse,
    std::array<uint16_t, 2> {200}
  );
}

HTTP::Response<Serialization::JsonAPI::HubInfoResponse> HTTP::JsonAPI::GetHubInfo(const Config::BackendConfig& backend)
{
  const std::string uri = backendUri(backend.domain, "/1/device/self");

  return HTTP::GetJSON<Serialization::JsonAPI::HubInfoResponse>(
    uri,
    {
      {     "Accept", "application/json"},
      {"DeviceToken",  backend.authToken}
  },
    Serialization::JsonAPI::ParseHubInfoJsonResponse,
    std::array<uint16_t, 2> {200}
  );
}

HTTP::Response<Serialization::JsonAPI::AssignLcgResponse> HTTP::JsonAPI::AssignLcg(const Config::BackendConfig& backend)
{
  const std::string uri = backendUri(backend.domain, "/2/device/assignLCG?version=2");

  return HTTP::GetJSON<Serialization::JsonAPI::AssignLcgResponse>(
    uri,
    {
      {     "Accept", "application/json"},
      {"DeviceToken",  backend.authToken}
  },
    Serialization::JsonAPI::ParseAssignLcgJsonResponse,
    std::array<uint16_t, 2> {200}
  );
}
