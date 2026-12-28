#pragma once

// The hub around LanServer, as the tests set it. Both of its interfaces are on the host's loopback.
#include <cstdint>
#include <string>

namespace Hub {
  // Addresses for the fake interfaces; all are loopback, so moving between them is a route change
  inline constexpr const char* kAddress      = "127.0.0.1";
  inline constexpr const char* kOtherAddress = "127.0.0.2";
  inline constexpr const char* kWiFiAddress  = "127.0.0.3";
  inline constexpr const char* kNoLease      = "0.0.0.0";  // The link is up, but DHCP brought no address

  void SetAddress(const char* address);                    // Ethernet; nullptr takes the link down
  void SetWiFiAddress(const char* address);                // The station, likewise
  void SetKey(const std::string& key);                     // Empty disables the LAN API

  int EStopTriggers();
  void RevokeKeyOnNextEStop();     // Disables the LAN API from inside the next E-stop request
  int Commands();
  void SetEStopped(bool stopped);  // Commands are refused while stopped
  void SetGatewayConnected(bool connected);
  void PulseGatewayOnNextEStop();  // The next E-stop request brings the gateway up for just one look at it
}  // namespace Hub
