#pragma once

#include <cstddef>

namespace OpenShock::EthernetManager {
  // Brings up the board's Ethernet PHY. A no-op returning true on boards without Ethernet.
  // Requires esp_netif_init() and the default event loop (call after WiFiManager::Init()).
  bool Init();
  // True once Init() brought up a PHY, cable or not. False on boards without Ethernet or if it failed.
  bool IsStarted();
  bool IsLinkUp();
  bool HasIPAddress();
  bool GetIPv4(char* out, std::size_t len);
}  // namespace OpenShock::EthernetManager
