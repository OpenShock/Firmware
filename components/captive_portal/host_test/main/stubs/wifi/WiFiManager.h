#pragma once

#include <vector>

namespace OpenShock {
  struct WiFiNetwork { };
}  // namespace OpenShock

namespace OpenShock::WiFiManager {
  inline bool GetConnectedNetwork(WiFiNetwork&)
  {
    return false;
  }
  inline std::vector<WiFiNetwork> GetDiscoveredWiFiNetworks()
  {
    return {};
  }
}  // namespace OpenShock::WiFiManager
