#pragma once

#include <sdkconfig.h>

#include <cstdint>

namespace OpenShock::NetworkManager {
  enum class Interface : uint8_t {
    None     = 0,
    WiFi     = 1,
    Ethernet = 2,
  };

  // Tracks which interfaces have an IP and posts OPENSHOCK_EVENT_NETWORK_* on changes.
  // Must be initialized before WiFiManager / EthernetManager so no IP event is missed.
  bool Init();

  // Once a second, catches up with what no event told: an address that came or went, an OPENSHOCK_EVENT_NETWORK_* that
  // couldn't be posted, and other DNS servers for the preferred interface (e.g. from a renewed lease).
  // Called from the main task, on every pass of its loop.
  void Update();

  // The interface currently providing IP connectivity, or Interface::None when none is up.
  // When both interfaces have an IP, Ethernet wins.
  Interface GetActive();

  // True when any interface has an IP assigned.
  bool HasIP();

  // Per-interface state (both may be true when dual-homed).
  bool IsWiFiConnected();
#if CONFIG_ETH_USE_ESP32_EMAC
  bool IsEthernetConnected();
#endif
}  // namespace OpenShock::NetworkManager
