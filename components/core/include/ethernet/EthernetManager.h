#pragma once

namespace OpenShock::EthernetManager {
  // Brings up the board's Ethernet PHY. A no-op returning true on boards without Ethernet.
  // Requires esp_netif_init() and the default event loop (call after WiFiManager::Init()).
  bool Init();
  // True once Init() brought up a PHY, cable or not. False on boards without Ethernet or if it failed.
  bool IsStarted();
}  // namespace OpenShock::EthernetManager
