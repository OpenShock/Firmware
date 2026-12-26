#pragma once

#include "http/HTTPRequestManager.h"
#include "serialization/JsonAPI.h"

#include <string_view>

namespace OpenShock::Config {
  struct BackendConfig;
}

namespace OpenShock::HTTP::JsonAPI {
  /// @brief Links the hub to the account with the given account link code, returns the hub token. Valid response codes: 200, 404
  /// @param domain The backend to ask. The returned token is for this domain only
  /// @param accountLinkCode
  /// @return
  HTTP::Response<Serialization::JsonAPI::AccountLinkResponse> LinkAccount(std::string_view domain, std::string_view accountLinkCode);

  /// @brief Gets the hub info for the given hub token. Valid response codes: 200, 401
  /// @param backend The domain to ask and its token, as one copy: see BackendConfig.h
  /// @return
  HTTP::Response<Serialization::JsonAPI::HubInfoResponse> GetHubInfo(const Config::BackendConfig& backend);

  /// @brief Requests a Live Control Gateway to connect to. Valid response codes: 200, 401
  /// @param backend The domain to ask and its token, as one copy: see BackendConfig.h
  /// @return
  HTTP::Response<Serialization::JsonAPI::AssignLcgResponse> AssignLcg(const Config::BackendConfig& backend);
}  // namespace OpenShock::HTTP::JsonAPI
