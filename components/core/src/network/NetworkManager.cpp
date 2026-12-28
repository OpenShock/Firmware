#include "network/NetworkManager.h"

const char* const TAG = "NetworkManager";

#include "events/Events.h"
#include "Logging.h"
#include "SimpleMutex.h"
#include "Temporal.h"
#include "wifi/WiFiManager.h"

#include <sdkconfig.h>
#if CONFIG_ETH_USE_ESP32_EMAC
#include <esp_eth.h>
#endif
#include <esp_event.h>
#include <esp_netif.h>

#include <atomic>

using namespace OpenShock;

static bool s_postFailed              = false;  // Retry missed notifications under s_mutex.
static OpenShock::SimpleMutex s_mutex = {};     // Serializes state transitions so UP/DOWN edges are posted once
static std::atomic<bool> s_wifiHasIp  = false;
#if CONFIG_ETH_USE_ESP32_EMAC
static std::atomic<bool> s_ethHasIp       = false;
static std::atomic<bool> s_ethLinkUp      = false;
static NetworkManager::Interface s_routed = NetworkManager::Interface::None;  // Last one made the default, under s_mutex

// Posted to ourselves when an Ethernet link comes up, so it is handled after every handler of that link event
ESP_EVENT_DEFINE_BASE(NETWORK_PRIVATE_EVENTS);
enum {
  NETWORK_PRIVATE_EVENT_ETH_LINK_UP,
};
#endif
static constexpr int64_t kRouteRefreshIntervalMs = 1000;

static NetworkManager::Interface computePreferred()
{
#if CONFIG_ETH_USE_ESP32_EMAC
  if (s_ethHasIp.load(std::memory_order_relaxed)) return NetworkManager::Interface::Ethernet;
#endif
  if (s_wifiHasIp.load(std::memory_order_relaxed)) return NetworkManager::Interface::WiFi;
  return NetworkManager::Interface::None;
}

[[maybe_unused]] static const char* ifaceName(NetworkManager::Interface iface)  // Only used in logs, which may be compiled out
{
  switch (iface) {
    case NetworkManager::Interface::WiFi:
      return "WiFi";
#if CONFIG_ETH_USE_ESP32_EMAC
    case NetworkManager::Interface::Ethernet:
      return "Ethernet";
#endif
    default:
      return "None";
  }
}

// Requires s_mutex.
static void postNetworkEvent(int32_t eventId, NetworkManager::Interface iface)
{
  openshock_network_event_t payload = {static_cast<uint8_t>(iface)};

  esp_err_t err = esp_event_post(OPENSHOCK_EVENTS, eventId, &payload, sizeof(payload), 0);
  if (err != ESP_OK) {
    s_postFailed = true;  // Update() announces the state again
    OS_LOGW(TAG, "Failed to post network event %ld: %s", static_cast<long>(eventId), esp_err_to_name(err));
  }
}

#if CONFIG_ETH_USE_ESP32_EMAC
// Route outgoing traffic through the preferred interface, and use its DNS servers: esp_netif copies them into lwIP's one
// global list when the default is set (CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF). Harmless to repeat. Requires s_mutex.
static void setDefaultNetif(NetworkManager::Interface iface)
{
  const char* key = nullptr;
  switch (iface) {
    case NetworkManager::Interface::WiFi:
      key = "WIFI_STA_DEF";
      break;
    case NetworkManager::Interface::Ethernet:
      key = "ETH_DEF";
      break;
    default:
      return;
  }

  esp_netif_t* netif = esp_netif_get_handle_from_ifkey(key);
  if (netif == nullptr) {
    OS_LOGW(TAG, "No netif handle for %s", key);
    return;
  }

  esp_err_t err = esp_netif_set_default_netif(netif);
  if (err != ESP_OK) {
    OS_LOGW(TAG, "Failed to set default netif to %s: %s", key, esp_err_to_name(err));
    return;
  }

  if (s_routed != iface) {
    s_routed = iface;
    OS_LOGI(TAG, "Default netif set to %s", key);
  }
}

// lwIP's DNS server list doesn't stay the default interface's own: esp_netif empties it whenever any interface starts
// DHCP, and doesn't update it when a renewed lease brings other servers. Setting the default again restores it.
static void refreshRoute()
{
  OpenShock::ScopedLock lock__(&s_mutex);
  setDefaultNetif(computePreferred());
}
#endif

// Whether the interface can be used right now, whatever the events said so far. The link is checked as well: esp_netif
// takes an interface down in a handler of the same event that tells us, and may not have got to it yet.
static bool isUsable(NetworkManager::Interface iface)
{
#if CONFIG_ETH_USE_ESP32_EMAC
  const bool ethernet = iface == NetworkManager::Interface::Ethernet;
  if (ethernet ? !s_ethLinkUp.load(std::memory_order_relaxed) : !WiFiManager::IsConnected()) {
    return false;
  }

  esp_netif_t* netif = esp_netif_get_handle_from_ifkey(ethernet ? "ETH_DEF" : "WIFI_STA_DEF");
#else
  (void)iface;
  if (!WiFiManager::IsConnected()) return false;
  esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
#endif
  esp_netif_ip_info_t info;
  return netif != nullptr && esp_netif_is_netif_up(netif) && esp_netif_get_ip_info(netif, &info) == ESP_OK && info.ip.addr != 0;
}

// Requires s_mutex.
static void setHasIp(NetworkManager::Interface iface, bool hasIp)
{
  bool hadAny                             = NetworkManager::HasIP();
  NetworkManager::Interface prevPreferred = computePreferred();

  if (iface == NetworkManager::Interface::WiFi) {
    s_wifiHasIp.store(hasIp, std::memory_order_relaxed);
#if CONFIG_ETH_USE_ESP32_EMAC
  } else if (iface == NetworkManager::Interface::Ethernet) {
    s_ethHasIp.store(hasIp, std::memory_order_relaxed);
#endif
  } else {
    return;
  }

  bool hasAny                            = NetworkManager::HasIP();
  NetworkManager::Interface newPreferred = computePreferred();

#if CONFIG_ETH_USE_ESP32_EMAC
  if (hasAny && (newPreferred != prevPreferred || (hasIp && iface == newPreferred))) {
    setDefaultNetif(newPreferred);
  }
#endif
  const bool changed = hadAny != hasAny || newPreferred != prevPreferred;
  if (changed || (hasIp && iface == newPreferred)) {
    s_postFailed = false;  // What follows says all there is to say
  }

  if (!hadAny && hasAny) {
    OS_LOGI(TAG, "Network UP via %s", ifaceName(newPreferred));
    postNetworkEvent(OPENSHOCK_EVENT_NETWORK_UP, newPreferred);
    postNetworkEvent(OPENSHOCK_EVENT_NETWORK_GOT_IP, newPreferred);
  } else if (hadAny && !hasAny) {
    OS_LOGW(TAG, "Network DOWN");
    postNetworkEvent(OPENSHOCK_EVENT_NETWORK_DOWN, NetworkManager::Interface::None);
  } else if (hasAny && ((hasIp && iface == newPreferred) || newPreferred != prevPreferred)) {
    OS_LOGI(TAG, "Network GOT_IP via %s (preferred was %s)", ifaceName(newPreferred), ifaceName(prevPreferred));
    postNetworkEvent(OPENSHOCK_EVENT_NETWORK_GOT_IP, newPreferred);
  }
}

static void onIpLost(NetworkManager::Interface iface)
{
  OpenShock::ScopedLock lock__(&s_mutex);
  setHasIp(iface, false);
}

// DHCP finishes on lwIP's task, so its event can be queued behind the one for a link that went down meanwhile. The
// address is gone by then, and no further event would tell us so for two minutes.
static void onGotIp(NetworkManager::Interface iface)
{
  OpenShock::ScopedLock lock__(&s_mutex);
  if (!isUsable(iface)) {
    OS_LOGW(TAG, "Ignoring an IP address %s no longer has", ifaceName(iface));
    return;
  }
  setHasIp(iface, true);
}

// WiFi connectivity comes from WiFiManager's coarse state, which already folds in STA disconnects and lost IPs.
static void handleWiFiStateChanged(void* arg, esp_event_base_t base, int32_t id, void* data)
{
  (void)arg;
  (void)base;
  (void)id;

  switch (*static_cast<OpenShockWiFiState*>(data)) {
    case OPENSHOCK_WIFI_STATE_GOT_IP:
      onGotIp(NetworkManager::Interface::WiFi);
      break;
#if CONFIG_ETH_USE_ESP32_EMAC
    case OPENSHOCK_WIFI_STATE_CONNECTED:
      // Posted by a handler of the driver's own event, so by now all of those ran and DHCP has started
      refreshRoute();
      break;
#endif
    case OPENSHOCK_WIFI_STATE_DISCONNECTED:
      onIpLost(NetworkManager::Interface::WiFi);
      break;
    default:
      break;
  }
}

#if CONFIG_ETH_USE_ESP32_EMAC
static void handleIpEvent(void* arg, esp_event_base_t base, int32_t id, void* data)
{
  (void)arg;
  (void)base;
  (void)data;

  switch (id) {
    case IP_EVENT_ETH_GOT_IP:
      onGotIp(NetworkManager::Interface::Ethernet);
      break;
    case IP_EVENT_ETH_LOST_IP:
      onIpLost(NetworkManager::Interface::Ethernet);
      break;
    default:
      break;
  }
}

static void handleEthEvent(void* arg, esp_event_base_t base, int32_t id, void* data)
{
  (void)arg;
  (void)base;
  (void)data;

  switch (id) {
    case ETHERNET_EVENT_CONNECTED:
    {
      s_ethLinkUp.store(true, std::memory_order_relaxed);
      // DHCP starts in a handler that runs after this one. If the post fails, Update() catches up.
      esp_err_t err = esp_event_post(NETWORK_PRIVATE_EVENTS, NETWORK_PRIVATE_EVENT_ETH_LINK_UP, nullptr, 0, 0);
      if (err != ESP_OK) {
        OS_LOGW(TAG, "Failed to post Ethernet link event: %s", esp_err_to_name(err));
      }
      break;
    }
    case ETHERNET_EVENT_STOP:
    case ETHERNET_EVENT_DISCONNECTED:
      // LOST_IP isn't emitted until the DHCP lease times out; drop the IP ourselves on link loss for faster failover.
      s_ethLinkUp.store(false, std::memory_order_relaxed);
      onIpLost(NetworkManager::Interface::Ethernet);
      break;
    default:
      break;
  }
}

static void handlePrivateEvent(void* arg, esp_event_base_t base, int32_t id, void* data)
{
  (void)arg;
  (void)base;
  (void)id;
  (void)data;

  refreshRoute();
}
#endif

bool NetworkManager::Init()
{
  esp_err_t err;

  err = esp_event_handler_register(OPENSHOCK_EVENTS, OPENSHOCK_EVENT_WIFI_STATE_CHANGED, handleWiFiStateChanged, nullptr);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register WiFi state handler: %s", esp_err_to_name(err));
    return false;
  }

#if CONFIG_ETH_USE_ESP32_EMAC
  err = esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, handleIpEvent, nullptr);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register IP_EVENT handler: %s", esp_err_to_name(err));
    return false;
  }

  err = esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, handleEthEvent, nullptr);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register ETH_EVENT handler: %s", esp_err_to_name(err));
    return false;
  }

  err = esp_event_handler_register(NETWORK_PRIVATE_EVENTS, NETWORK_PRIVATE_EVENT_ETH_LINK_UP, handlePrivateEvent, nullptr);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register Ethernet link handler: %s", esp_err_to_name(err));
    return false;
  }
#endif
  return true;
}

void NetworkManager::Update()
{
  static int64_t lastRefresh = 0;

  int64_t now = OpenShock::millis();
  if (now - lastRefresh < kRouteRefreshIntervalMs) {
    return;
  }
  lastRefresh = now;

  OpenShock::ScopedLock lock__(&s_mutex);

  // Any of the events may have been lost to a full queue, and nobody sends them again. An expired lease is reported only
  // after two minutes (CONFIG_ESP_NETIF_IP_LOST_TIMER_INTERVAL), though its address is gone at once.
  // Interfaces that come up go first, so that moving from one to the other doesn't look like an outage.
  const bool wifi = isUsable(Interface::WiFi);
#if CONFIG_ETH_USE_ESP32_EMAC
  const bool ethernet = isUsable(Interface::Ethernet);
  for (bool up : {true, false}) {
    if (wifi == up && s_wifiHasIp.load(std::memory_order_relaxed) != up) {
      setHasIp(Interface::WiFi, up);
    }
    if (ethernet == up && s_ethHasIp.load(std::memory_order_relaxed) != up) {
      setHasIp(Interface::Ethernet, up);
    }
  }
#else
  if (wifi != s_wifiHasIp.load(std::memory_order_relaxed)) {
    setHasIp(Interface::WiFi, wifi);
  }
#endif
  if (s_postFailed) {
    s_postFailed         = false;
    const auto preferred = computePreferred();
    postNetworkEvent(preferred == Interface::None ? OPENSHOCK_EVENT_NETWORK_DOWN : OPENSHOCK_EVENT_NETWORK_GOT_IP, preferred);
  }

#if CONFIG_ETH_USE_ESP32_EMAC
  setDefaultNetif(computePreferred());
#endif
}

NetworkManager::Interface NetworkManager::GetActive()
{
  return computePreferred();
}

bool NetworkManager::HasIP()
{
  return computePreferred() != Interface::None;
}

bool NetworkManager::IsWiFiConnected()
{
  return s_wifiHasIp.load(std::memory_order_relaxed);
}

#if CONFIG_ETH_USE_ESP32_EMAC
bool NetworkManager::IsEthernetConnected()
{
  return s_ethHasIp.load(std::memory_order_relaxed);
}
#endif
