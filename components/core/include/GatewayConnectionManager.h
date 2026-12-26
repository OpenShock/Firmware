#pragma once

#include "enums/AccountLinkResultCode.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace OpenShock::GatewayConnectionManager {
  [[nodiscard]] bool Init();

  bool IsConnected();

  bool IsLinked();
  AccountLinkResultCode Link(std::string_view linkCode);
  /// @brief Forgets the backend auth token and disconnects.
  /// @return False if the token could not be removed from flash, in which case the hub stays linked and connected.
  bool UnLink();
  /// @brief Stores a backend auth token directly (e.g. from the serial console) and reconnects with it.
  bool SetAuthToken(std::string authToken);

  bool SendMessageTXT(std::string_view data);
  bool SendMessageBIN(std::span<const uint8_t> data);

  /// @brief Restarts the hub from the main task. Gateway messages arrive on the websocket task, which cannot close its
  /// own client, so a restart requested there is deferred to Update().
  void RequestRestart();

  void Update();
}  // namespace OpenShock::GatewayConnectionManager
