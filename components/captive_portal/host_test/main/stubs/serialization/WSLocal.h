#pragma once

#include "util/FunctionRef.h"
#include "wifi/WiFiManager.h"

#include <cstdint>
#include <span>
#include <vector>

namespace OpenShock::Serialization::Types {
  enum class WifiNetworkEventType {
    Discovered
  };
}  // namespace OpenShock::Serialization::Types

namespace OpenShock::Serialization::Local {
  using Callback = Util::FunctionRef<bool(std::span<const uint8_t>)>;

  // One recognizable byte each: 'R'eady and 'N'etworks
  inline bool SerializeReadyMessage(const WiFiNetwork*, bool, uint8_t, Callback send)
  {
    const uint8_t data[] = {'R'};
    return send(data);
  }
  inline bool SerializeWiFiNetworksEvent(Types::WifiNetworkEventType, const std::vector<WiFiNetwork>&, Callback send)
  {
    const uint8_t data[] = {'N'};
    return send(data);
  }
}  // namespace OpenShock::Serialization::Local
