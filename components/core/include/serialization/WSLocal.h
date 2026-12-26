#pragma once

#include "serialization/CallbackFn.h"
#include "wifi/WiFiScanStatus.h"

#include "serialization/_fbs/WifiNetworkEventType_generated.h"

#include <string_view>
#include <vector>

namespace OpenShock {
  class WiFiNetwork;
}

namespace OpenShock::Serialization::Local {
  bool SerializeErrorMessage(std::string_view message, Common::SerializationCallbackFn callback);
  bool SerializeReadyMessage(const WiFiNetwork* connectedNetwork, bool accountLinked, Common::SerializationCallbackFn callback);
  bool SerializeWiFiScanStatusChangedEvent(OpenShock::WiFiScanStatus status, Common::SerializationCallbackFn callback);
  bool SerializeWiFiNetworkEvent(Types::WifiNetworkEventType eventType, const WiFiNetwork& network, Common::SerializationCallbackFn callback);
  /// @brief Calls `callback` once per 16 networks (once if there are none). False if any call failed.
  bool SerializeWiFiNetworksEvent(Types::WifiNetworkEventType eventType, const std::vector<WiFiNetwork>& networks, Common::SerializationCallbackFn callback);
  bool SerializeWiFiGotIpEvent(const char* ip, Common::SerializationCallbackFn callback);
  bool SerializeAccountLinkStatusEvent(bool linked, Common::SerializationCallbackFn callback);
}  // namespace OpenShock::Serialization::Local
