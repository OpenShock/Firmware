#pragma once

#include <esp_event.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace HostFake {
  extern int64_t Now;         // OpenShock::millis()
  extern bool FailEventPost;  // esp_event_post reports a full queue

  void Reset();
  /// @brief Queues an event the way a driver does (never refused).
  void Post(esp_event_base_t base, int32_t id, const void* data = nullptr, size_t size = 0);
  /// @brief Loses the queued events, as if the queue had been full.
  void DropEvents();
  /// @brief Handles queued events, and those they cause, until none are left.
  void RunEvents();

  // --- WiFi ---

  void JoinWiFi();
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
}  // namespace HostFake
