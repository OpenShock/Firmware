#pragma once

// The simulated hub core's network code runs on in these tests. Everything runs on the test thread and only when told
// to: events queue up until RunEvents(), and the WiFi task runs a given number of its 1 s passes in RunWiFiTask().
#include "enums/ShockerCommandType.h"
#include "http/JsonAPI.h"
#include "serialization/_fbs/HubToLocalMessage_generated.h"
#include "wifi/WiFiCredentials.h"

#include <esp_event.h>
#include <esp_wifi_types.h>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace HostFake {
  using Bssid = std::array<uint8_t, 6>;

  // --- Time and events ---

  extern int64_t Now;         // OpenShock::millis()
  extern bool FailEventPost;  // esp_event_post reports a full queue

  /// @brief Forgets the APs, credentials, token and connections, and lets every retry delay run out.
  void Reset();
  /// @brief Queues an event the way a driver does (never refused).
  void Post(esp_event_base_t base, int32_t id, const void* data = nullptr, size_t size = 0);
  /// @brief Loses the queued events, as if the queue had been full.
  void DropEvents();
  /// @brief Handles queued events, and those they cause, until none are left.
  void RunEvents();

  // --- WiFi ---

  struct AccessPoint {
    std::string ssid;
    Bssid bssid;
    bool hidden = false;  // Scanned without its name; answers a connect that gives it
    int8_t rssi = -50;
  };
  extern std::vector<AccessPoint> Air;           // The APs in range
  extern std::vector<std::string> Connects;      // The SSID of every esp_wifi_connect()
  extern int Disconnects;                        // esp_wifi_disconnect() calls
  extern int Scans;                              // Scans started
  extern bool FailScanStart;                     // esp_wifi_scan_start() fails
  extern bool FailScan;                          // Scans end with a failure status
  extern std::function<void()> OnWiFiSetConfig;  // Called by esp_wifi_set_config(), right before the connect

  /// @brief Runs passes of the WiFi task, a second apart, and the events each one causes.
  void RunWiFiTask(int passes);
  /// @brief The associated SSID, or empty.
  std::string ConnectedSSID();
  /// @brief The link drops, as when the AP restarts.
  void DropWiFi();
  /// @brief The station's DHCP lease arrives, bringing DNS server `dns`.
  void WiFiLease(int dns);

  // --- Ethernet and the network stack ---

  /// @brief Registers the event handlers esp_netif's glue has, which start and stop DHCP. They run after core's.
  void StartNetifHandlers();
  void EthernetLink(bool up);
  void EthernetLease(int dns);
  /// @brief A lease ends with the link still up. The address is gone at once; esp_netif's event follows two minutes later.
  void ExpireLease(const char* ifkey);
  /// @brief A lease renewed with another DNS server: no event tells.
  void RenewLease(const char* ifkey, int dns);
  extern std::function<void()> OnEthernetDown;  // Called once, right before a lost link takes the interface down
  struct IpEvent {
    int32_t id;                                 // OPENSHOCK_EVENT_NETWORK_*
    uint8_t iface;
    bool operator==(const IpEvent&) const = default;
  };
  extern std::vector<IpEvent> IpEvents;  // Every one posted
  extern int GlobalDns;                  // lwIP's active DNS server; 0 for none
  extern std::string DefaultNetif;       // if_key of the default interface

  // --- Config ---

  extern std::vector<OpenShock::Config::WiFiCredentials> Credentials;
  extern std::string AuthToken;
  extern bool FailTokenSave;  // Storing or clearing the token fails and changes nothing

  // --- Backend and gateway ---

  extern int HubInfoCode;                    // Status GetHubInfo answers with
  extern int AssignLcgCode;                  // Status AssignLcg answers with
  extern std::vector<std::string> HubInfos;  // The token of every GetHubInfo request
  extern std::vector<std::string> Assigns;   // The token of every AssignLcg request
  extern std::function<void()> OnAssignLcg;  // Called while that request is in flight
  extern int LiveClients;                    // GatewayClients not yet destroyed
  extern int GatewayConnects;                // GatewayClient::connect() calls, which succeed at once

  // --- Portal ---

  struct Message {
    std::vector<uint8_t> data;
    const OpenShock::Serialization::Local::HubToLocalMessage* get() const { return OpenShock::Serialization::Local::GetHubToLocalMessage(data.data()); }
  };
  extern std::vector<Message> Portal;  // Everything broadcast to the portal, verified

  struct NetworkEvent {
    OpenShock::Serialization::Types::WifiNetworkEventType type;
    std::string ssid;
    bool saved;
  };
  /// @brief The networks of every WiFi network event in `Portal` of that type.
  std::vector<NetworkEvent> NetworkEvents(OpenShock::Serialization::Types::WifiNetworkEventType type);
  int CountPortal(OpenShock::Serialization::Local::HubToLocalMessagePayload type);

  // --- Shocker commands ---

  extern std::vector<uint16_t> Commands;  // The shocker ID of every CommandHandler::HandleCommand()
}  // namespace HostFake
