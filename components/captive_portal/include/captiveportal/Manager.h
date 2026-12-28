#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace OpenShock::CaptivePortal {
  [[nodiscard]] bool Init();

  void SetAlwaysEnabled(bool alwaysEnabled);
  bool IsAlwaysEnabled();

  /// @brief Signal that the user has completed setup. The portal will close once the device is fully online.
  void SetUserDone();

  /// @brief Stops the portal and keeps it closed until ReleaseForceClose(). Returns once fully torn down.
  bool ForceClose(uint32_t timeoutMs);
  void ReleaseForceClose();

  bool IsRunning();
  /// @brief Whether any part of a portal exists. Unlike IsRunning(), also true while one starts and until its servers
  ///        and access point are completely gone, which is what stopping the WiFi driver has to wait for.
  bool IsActive();

  /// @brief The fixed IPv4 address the captive portal AP serves from (e.g. "4.3.2.1").
  const char* ApIPv4String();

  /// @brief The lwIP name of the captive portal AP's network interface (e.g. "ap1"), for binding sockets to it.
  /// Empty until the portal has started once.
  const char* ApInterfaceName();

  bool SendMessageTXT(uint8_t socketId, std::string_view data);
  bool SendMessageBIN(uint8_t socketId, std::span<const uint8_t> data);

  bool BroadcastMessageTXT(std::string_view data);
  bool BroadcastMessageBIN(std::span<const uint8_t> data);
}  // namespace OpenShock::CaptivePortal
