#pragma once

#include "wifi/WiFiNetwork.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace OpenShock::WiFiManager {
  /// @brief Initializes the WiFiManager
  /// @return True if the WiFiManager was initialized successfully
  [[nodiscard]] bool Init();

  /// @brief Saves a network to the config
  /// @param ssid SSID of the network
  /// @param password Password of the network
  /// @param connect Whether to connect to the network after saving
  /// @return True if the network was saved successfully
  bool Save(const char* ssid, std::string_view password, bool connect = true, wifi_auth_mode_t authMode = WIFI_AUTH_MAX);

  /// @brief Removes a network from the config by it's SSID
  /// @param ssid SSID of the network
  /// @return True if the network was removed successfully
  bool Forget(const char* ssid);

  /// @brief Refreshes all the networks with updated credential IDs from the config
  /// @return True if the networks were refreshed successfully
  bool RefreshNetworkCredentials();

  /// @brief Connects to a saved network by it's SSID
  /// @param ssid SSID of the network
  /// @return True if the saved network was found and the connection process was started successfully
  bool Connect(const char* ssid);

  /// @brief Disconnects from the currently connected network
  void Disconnect();

  /// @brief Whether the WiFi radio is wanted on. True after every boot: the setting is not saved.
  bool IsRadioEnabled();
  /// Whether the driver is started, which may lag the requested setting. False from just before it is stopped.
  bool IsRadioRunning();

  /// @brief Turns the WiFi radio off or back on until the next restart. Off ends the network connection (and with it
  /// the gateway connection) and closes the captive portal's access point, which stays closed; the hub then only takes
  /// commands locally, e.g. over serial. Returns at once: the driver is stopped or started shortly after, on the
  /// WiFi task, once the portal has closed.
  void SetRadioEnabled(bool enabled);

  /// @brief Checks if the hub is currently connected to a network
  /// @return True if the hub is connected to a network
  bool IsConnected();

  /// @brief Gets the currently connected network
  /// @param network Variable to store the network info in
  /// @return True if the hub is connected to a network
  bool GetConnectedNetwork(OpenShock::WiFiNetwork& network);

  /// @brief Gets the hubs IP address if it's connected to a network (IPv4)
  /// @param ipAddress Receives the dotted-quad address, NUL-terminated ("255.255.255.255" + NUL fits); left
  ///                  untouched when this returns false
  /// @return True if the hub is connected to a network
  bool GetIPAddress(std::span<char, 16> ipAddress);

  /// @brief Gets a copy of the vector of discovered WiFi networks
  /// @return Vector of discovered WiFiNetworks
  std::vector<WiFiNetwork> GetDiscoveredWiFiNetworks();
}  // namespace OpenShock::WiFiManager
