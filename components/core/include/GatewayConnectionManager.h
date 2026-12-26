#pragma once

#include "enums/AccountLinkResultCode.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace OpenShock::Config {
  struct BackendConfig;
  enum class BackendTokenUpdate : uint8_t;
}  // namespace OpenShock::Config

namespace OpenShock::GatewayConnectionManager {
  [[nodiscard]] bool Init();

  bool IsConnected();

  bool IsLinked();
  AccountLinkResultCode Link(std::string_view linkCode);
  /// @brief Forgets the backend auth token and disconnects.
  /// @return False if the token could not be removed from flash, in which case the hub stays linked and connected.
  bool UnLink();
  /// @brief Stores a backend auth token directly (e.g. from the serial console) and reconnects with it.
  /// @param expected The backend config the token was checked with: if it is no longer current, nothing is stored
  Config::BackendTokenUpdate SetAuthToken(const Config::BackendConfig& expected, std::string authToken);

  bool SendMessageTXT(std::string_view data);
  bool SendMessageBIN(std::span<const uint8_t> data);

  void Update();
}  // namespace OpenShock::GatewayConnectionManager
