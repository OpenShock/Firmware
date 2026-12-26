#pragma once

// The hub around LanServer, as the tests set it. Only one "ETH_DEF" interface exists, on the host's loopback.
#include <cstdint>
#include <string>

namespace Hub {
  // Addresses of the fake interface; both are loopback, so moving between them is a route change
  inline constexpr const char* kAddress      = "127.0.0.1";
  inline constexpr const char* kOtherAddress = "127.0.0.2";

  void SetAddress(const char* address);  // nullptr takes the link down
  void SetKey(const std::string& key);   // Empty disables the LAN API

  int EStopTriggers();
  void RevokeKeyOnNextEStop();  // Disables the LAN API from inside the next E-stop request
  int Commands();
  void SetGatewayConnected(bool connected);
}  // namespace Hub
