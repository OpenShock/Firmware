#include <freertos/FreeRTOS.h>

#include "wifi/WiFiManager.h"

const char* const TAG = "WiFiManager";

#include "AppHooks.h"
#include "events/Events.h"
#include "FormatHelpers.h"
#include "Logging.h"
#include "serialization/WSLocal.h"
#include "Temporal.h"
#include "util/FunctionRef.h"
#include "util/TaskUtils.h"
#include "wifi/WiFiConfig.h"
#include "wifi/WiFiNetwork.h"
#include "wifi/WiFiPolicy.h"
#include "wifi/WiFiScanManager.h"

#include <esp_netif.h>
#include <esp_wifi.h>
#include <esp_wifi_default.h>

#include "SimpleMutex.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

using namespace OpenShock;

/// Returns a user-friendly disconnect reason, or nullptr for obscure/protocol-level errors.
static const char* wifiDisconnectReason(uint8_t reason)
{
  switch (reason) {
    // Authentication / password issues
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_802_1X_AUTH_FAILED:
      return "Authentication failed, check your password";

    // Network not reachable
    case WIFI_REASON_NO_AP_FOUND:
      return "Network not found, is it in range?";
    case WIFI_REASON_BEACON_TIMEOUT:
      return "Lost connection to the network, out of range?";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
      return "The network's security is weaker than when it was saved, save it again to connect";
    case WIFI_REASON_CONNECTION_FAIL:
      return "Could not connect to the network";

    // AP rejected us
    case WIFI_REASON_ASSOC_TOOMANY:
      return "Network is full, too many devices connected";
    case WIFI_REASON_NOT_ENOUGH_BANDWIDTH:
      return "Network is too busy, try again later";
    case WIFI_REASON_ASSOC_FAIL:
      return "Network rejected the connection";
    case WIFI_REASON_NOT_AUTHORIZED_THIS_LOCATION:
      return "Network rejected the connection";

    // Normal disconnects
    case WIFI_REASON_AUTH_LEAVE:
    case WIFI_REASON_ASSOC_LEAVE:
    case WIFI_REASON_STA_LEAVING:
      return "Disconnected from the network";
    case WIFI_REASON_AP_INITIATED:
      return "Disconnected by the network";
    case WIFI_REASON_ROAMING:
      return "Switching access points";

    // Timeouts
    case WIFI_REASON_DISASSOC_DUE_TO_INACTIVITY:  // formerly WIFI_REASON_ASSOC_EXPIRE (renamed in ESP-IDF 6)
    case WIFI_REASON_TIMEOUT:
    case WIFI_REASON_MISSING_ACKS:
      return "Connection timed out";

    // Everything else is too technical for the user
    default:
      return nullptr;
  }
}

enum class WiFiState : uint8_t {
  Disconnected = 0,
  Connecting   = 1 << 0,
  Connected    = 1 << 1,
};

static esp_netif_t* s_staNetif = nullptr;
static std::atomic<WiFiState> s_wifiState {WiFiState::Disconnected};
static uint8_t s_connectedBSSID[6]                   = {0};  // Guarded by s_networksMutex
static std::atomic<uint8_t> s_connectedCredentialsID = 0;
static std::atomic<uint8_t> s_preferredCredentialsID = 0;
// Set when the user disconnects: the hub then stays offline until it is told to connect (Connect, Save), is
// given a new list of networks over serial (RefreshNetworkCredentials) or restarts,
// instead of the update task rejoining the network a second later.
static std::atomic<bool> s_autoConnectHold = false;
// The connect under way is a background try for a hidden network that may not even be in range: failing is expected,
// so it is not reported to the user.
static std::atomic<bool> s_hiddenConnect = false;
static OpenShock::SimpleMutex s_networksMutex;
static std::vector<WiFiNetwork> s_wifiNetworks;
static WiFiPolicy::HiddenConnectSchedule s_hiddenSchedule(CONFIG_OPENSHOCK_WIFI_CONNECT_BACKOFF_MAX_MS);  // Guarded by s_networksMutex

// Skip serializing when no portal is running
static void portalBroadcastNetworkEvent(Serialization::Types::WifiNetworkEventType eventType, const WiFiNetwork& network)
{
  if (!AppHooks::CaptivePortalIsRunning()) return;
  Serialization::Local::SerializeWiFiNetworkEvent(eventType, network, AppHooks::CaptivePortalBroadcastMessageBIN);
}
static void portalBroadcastNetworksEvent(Serialization::Types::WifiNetworkEventType eventType, const std::vector<WiFiNetwork>& networks)
{
  if (!AppHooks::CaptivePortalIsRunning()) return;
  Serialization::Local::SerializeWiFiNetworksEvent(eventType, networks, AppHooks::CaptivePortalBroadcastMessageBIN);
}
static void portalBroadcastError(std::string_view message)
{
  if (!AppHooks::CaptivePortalIsRunning()) return;
  Serialization::Local::SerializeErrorMessage(message, AppHooks::CaptivePortalBroadcastMessageBIN);
}

// Broadcast a coarse connectivity change on the OpenShock event bus. Posted with a
// short timeout because this runs on the default event loop task (posting to the
// same loop must never block on a full queue).
static void postWiFiState(OpenShockWiFiState state)
{
  esp_err_t err = esp_event_post(OPENSHOCK_EVENTS, OPENSHOCK_EVENT_WIFI_STATE_CHANGED, &state, sizeof(state), pdMS_TO_TICKS(100));
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to post WiFi state event: %s", esp_err_to_name(err));
  }
}

static bool attractivityComparer(const WiFiNetwork& a, const WiFiNetwork& b)
{
  // Networks with credentials sort before those without
  if (a.credentialsID != 0 && b.credentialsID == 0) return true;
  if (a.credentialsID == 0 && b.credentialsID != 0) return false;

  // Fewer connect attempts is more attractive
  if (a.connectAttempts != b.connectAttempts) return a.connectAttempts < b.connectAttempts;

  // Higher RSSI is more attractive
  return a.rssi > b.rssi;
}
static bool isConnectRateLimited(const WiFiNetwork& net)
{
  if (net.lastConnectAttempt == 0) {
    return false;
  }

  // Back off from the first failure. Every attempt is an all-channel scan that takes the radio off the captive portal
  // AP's channel, so retrying every second starves portal clients.
  return OpenShock::millis() - net.lastConnectAttempt < WiFiPolicy::ConnectBackoffMs(net.connectAttempts, CONFIG_OPENSHOCK_WIFI_CONNECT_BACKOFF_MAX_MS);
}

static bool isSaved(Util::FunctionRef<bool(const Config::WiFiCredentials&)> predicate)
{
  return Config::AnyWiFiCredentials(predicate);
}
// All s_wifiNetworks helpers require s_networksMutex. The list is kept ordered by RSSI (strongest first), so lookups
// return the strongest matching BSSID; nothing else may reorder it.
static std::vector<WiFiNetwork>::iterator findNetwork(Util::FunctionRef<bool(WiFiNetwork&)> predicate)
{
  return std::find_if(s_wifiNetworks.begin(), s_wifiNetworks.end(), predicate);
}
static std::vector<WiFiNetwork>::iterator findNetworkBySSID(const char* ssid)
{
  return findNetwork([ssid](const WiFiNetwork& net) noexcept { return strcmp(net.ssid, ssid) == 0; });
}
static std::vector<WiFiNetwork>::iterator findNetworkByBSSID(const uint8_t (&bssid)[6])
{
  return findNetwork([bssid](const WiFiNetwork& net) noexcept { return memcmp(net.bssid, bssid, sizeof(bssid)) == 0; });
}

// Picks the most attractive saved, non-rate-limited network without reordering the list.
[[nodiscard]] static std::optional<OpenShock::Config::WiFiCredentials> getNextWiFiNetwork()
{
  const WiFiNetwork* best = nullptr;
  for (const WiFiNetwork& net : s_wifiNetworks) {
    if (net.credentialsID == 0 || isConnectRateLimited(net)) {
      continue;
    }

    if (best == nullptr || attractivityComparer(net, *best)) {
      best = &net;
    }
  }

  if (best == nullptr) {
    return std::nullopt;
  }

  return Config::TryGetWiFiCredentialsByID(best->credentialsID);
}

// Requires s_networksMutex. A saved network to try although no scan entry names it, or nullopt. Only while the last
// scans saw an access point that hides its name and could be it: otherwise the network is just out of range.
[[nodiscard]] static std::optional<OpenShock::Config::WiFiCredentials> getNextHiddenNetwork()
{
  if (std::none_of(s_wifiNetworks.begin(), s_wifiNetworks.end(), [](const WiFiNetwork& net) { return net.ssid[0] == '\0'; })) {
    return std::nullopt;
  }

  std::vector<uint8_t> candidates;
  for (const auto& creds : Config::GetWiFiCredentials()) {
    if (findNetworkBySSID(creds.ssid.c_str()) != s_wifiNetworks.end()) {
      continue;  // Its name is known, so getNextWiFiNetwork() handles it
    }
    auto it = findNetwork([&creds](const WiFiNetwork& net) { return net.ssid[0] == '\0' && WiFiPolicy::IsAuthModeAcceptable(net.authMode, creds.authMode); });
    if (it != s_wifiNetworks.end()) {
      candidates.push_back(creds.id);
    }
  }

  auto id = s_hiddenSchedule.next(candidates, OpenShock::millis());
  if (!id) {
    return std::nullopt;
  }
  return Config::TryGetWiFiCredentialsByID(*id);
}

// Requires s_networksMutex. Records the attempt, on every access point of the network since esp_wifi picks among them,
// and rejects the network if none of them offers the expected security. Returns the channel of the strongest one that
// does (0 if the network was not scanned), or nullopt if it is rejected.
[[nodiscard]] static std::optional<uint8_t> prepareConnectAttempt(const std::string& ssid, wifi_auth_mode_t expectedAuthMode)
{
  bool scanned = false;
  std::optional<uint8_t> channel;
  for (WiFiNetwork& net : s_wifiNetworks) {
    if (ssid != net.ssid) {
      continue;
    }
    scanned = true;

    // A rejected network counts as attempted too: it would otherwise stay the most attractive one, and no other saved
    // network would ever get a turn
    net.connectAttempts++;
    net.lastConnectAttempt = OpenShock::millis();

    if (!channel && WiFiPolicy::IsAuthModeAcceptable(net.authMode, expectedAuthMode)) {
      channel = net.channel;
    }
  }

  if (!scanned) {
    return uint8_t {0};  // Hidden or out of range; esp_wifi applies the auth mode threshold to whatever it finds
  }
  if (!channel) {
    OS_LOGW(TAG, "Rejecting network %s: its auth mode is weaker than the expected %d", ssid.c_str(), expectedAuthMode);
  }
  return channel;
}

[[nodiscard]] static std::optional<WiFiNetwork> getConnectedAPNetwork(uint8_t credentialsId)
{
  wifi_ap_record_t apRecord;
  if (esp_wifi_sta_get_ap_info(&apRecord) != ESP_OK) {
    return std::nullopt;
  }

  return WiFiNetwork(&apRecord, credentialsId);
}

// Must be called without s_networksMutex held, after prepareConnectAttempt(). A known `channel` (from a scan) lets
// esp_wifi probe just that channel instead of sweeping all of them.
static bool connectWiFi(const std::string& ssid, const std::string& password, wifi_auth_mode_t expectedAuthMode, const uint8_t* pinnedBssid = nullptr, uint8_t channel = 0)
{
  if (ssid.empty()) {
    OS_LOGW(TAG, "Cannot connect to network with empty SSID");
    return false;
  }

  if (pinnedBssid != nullptr) {
    OS_LOGV(TAG, "Connecting to network %s (pinned " BSSID_FMT ")", ssid.c_str(), BSSID_ARG(pinnedBssid));
  } else {
    OS_LOGV(TAG, "Connecting to network %s", ssid.c_str());
  }

  wifi_config_t config = {};
  std::strncpy(reinterpret_cast<char*>(config.sta.ssid), ssid.c_str(), sizeof(config.sta.ssid));
  std::strncpy(reinterpret_cast<char*>(config.sta.password), password.c_str(), sizeof(config.sta.password));
  // Let esp_wifi pick the strongest matching BSSID and retry a few times before giving up.
  config.sta.scan_method       = channel != 0 ? WIFI_FAST_SCAN : WIFI_ALL_CHANNEL_SCAN;
  config.sta.channel           = channel;
  config.sta.sort_method       = WIFI_CONNECT_AP_BY_SIGNAL;
  config.sta.failure_retry_cnt = 3;
  // esp_wifi picks the access point, and may see ones the scan list doesn't: have it apply the same minimum. Left alone
  // when the saved mode says nothing (esp_wifi then requires WPA2 for a password it could be used with).
  // Enterprise modes are left alone too, a passphrase can't join those anyway.
  if (int strength = WiFiPolicy::AuthStrength(expectedAuthMode); strength > 0 && strength < WiFiPolicy::kEnterpriseStrength) {
    config.sta.threshold.authmode = expectedAuthMode;
  }
  if (pinnedBssid != nullptr) {
    config.sta.bssid_set = true;
    std::memcpy(config.sta.bssid, pinnedBssid, sizeof(config.sta.bssid));
  }

  s_wifiState.store(WiFiState::Connecting, std::memory_order_relaxed);
  postWiFiState(OPENSHOCK_WIFI_STATE_CONNECTING);

  esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &config);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "esp_wifi_set_config failed: %s", esp_err_to_name(err));
    s_wifiState.store(WiFiState::Disconnected, std::memory_order_relaxed);
    postWiFiState(OPENSHOCK_WIFI_STATE_DISCONNECTED);
    return false;
  }

  err = esp_wifi_connect();
  if (err != ESP_OK) {
    OS_LOGE(TAG, "esp_wifi_connect failed: %s", esp_err_to_name(err));
    s_wifiState.store(WiFiState::Disconnected, std::memory_order_relaxed);
    postWiFiState(OPENSHOCK_WIFI_STATE_DISCONNECTED);
    return false;
  }

  return true;
}

static void evWiFiConnected(const wifi_event_sta_connected_t& info)
{
  s_wifiState.store(WiFiState::Connected, std::memory_order_relaxed);
  postWiFiState(OPENSHOCK_WIFI_STATE_CONNECTED);

  // info.ssid is not guaranteed null-terminated; bound by ssid_len.
  char ssid[33];
  size_t ssidLen = std::min(static_cast<size_t>(info.ssid_len), sizeof(ssid) - 1);
  memcpy(ssid, info.ssid, ssidLen);
  ssid[ssidLen] = '\0';

  ScopedLock lock__(&s_networksMutex);

  memcpy(s_connectedBSSID, info.bssid, sizeof(s_connectedBSSID));

  // By the name that was joined, not by the scan entry: a hidden network's entry has neither name nor credentials.
  // Looked up under s_networksMutex, see Forget().
  const uint8_t credentialsId = Config::GetWiFiCredentialsIDbySSID(ssid);
  s_connectedCredentialsID.store(credentialsId, std::memory_order_relaxed);

  // Every connect starts from saved credentials, so none means they were forgotten while connecting
  if (credentialsId == 0) {
    OS_LOGW(TAG, "Credentials for \"%s\" were removed while connecting, disconnecting", ssid);
    lock__.unlock();  // Not across a driver call
    esp_wifi_disconnect();
    return;
  }

  // The entry learns the name of a hidden network, so it is listed, and rejoined, like any other
  auto it = findNetworkByBSSID(info.bssid);
  if (it != s_wifiNetworks.end()) {
    memcpy(it->ssid, ssid, sizeof(it->ssid));
    it->credentialsID = credentialsId;
  }

  // A successful connection clears the retry throttling for every BSSID of this network
  for (WiFiNetwork& net : s_wifiNetworks) {
    if (strcmp(net.ssid, ssid) == 0) {
      net.connectAttempts    = 0;
      net.lastConnectAttempt = 0;
    }
  }
  s_hiddenSchedule.reset(credentialsId);

  if (it == s_wifiNetworks.end()) {
    OS_LOGI(TAG, "Connected to unscanned network \"%s\", BSSID: " BSSID_FMT, ssid, BSSID_ARG(info.bssid));
    if (auto network = getConnectedAPNetwork(credentialsId)) {
      portalBroadcastNetworkEvent(Serialization::Types::WifiNetworkEventType::Connected, *network);
    }
    return;
  }

  OS_LOGI(TAG, "Connected to network %s (" BSSID_FMT ")", ssid, BSSID_ARG(info.bssid));

  portalBroadcastNetworkEvent(Serialization::Types::WifiNetworkEventType::Connected, *it);
}
static void evWiFiGotIP(const ip_event_got_ip_t& info)
{
  uint8_t ip[4];
  memcpy(ip, &info.ip_info.ip.addr, sizeof(ip));

  OS_LOGI(TAG, "Got IP address " IPV4ADDR_FMT, IPV4ADDR_ARG(ip));

  postWiFiState(OPENSHOCK_WIFI_STATE_GOT_IP);

  char ipStr[16];
  snprintf(ipStr, sizeof(ipStr), IPV4ADDR_FMT, IPV4ADDR_ARG(ip));
  if (AppHooks::CaptivePortalIsRunning()) {
    Serialization::Local::SerializeWiFiGotIpEvent(ipStr, AppHooks::CaptivePortalBroadcastMessageBIN);
  }
}
static void evWiFiGotIP6(const ip_event_got_ip6_t& info)
{
  const uint8_t* ip6 = reinterpret_cast<const uint8_t*>(&info.ip6_info.ip.addr);

  OS_LOGI(TAG, "Got IPv6 address " IPV6ADDR_FMT, IPV6ADDR_ARG(ip6));

  postWiFiState(OPENSHOCK_WIFI_STATE_GOT_IP);
}
static void evWiFiDisconnected(const wifi_event_sta_disconnected_t& info)
{
  // Read before the state changes: from then on the update task may start the next connect
  const bool quiet = s_hiddenConnect.load(std::memory_order_relaxed) && s_wifiState.load(std::memory_order_relaxed) != WiFiState::Connected;

  s_wifiState.store(WiFiState::Disconnected, std::memory_order_relaxed);
  s_connectedCredentialsID.store(0, std::memory_order_relaxed);
  postWiFiState(OPENSHOCK_WIFI_STATE_DISCONNECTED);

  char ssid[33];
  size_t ssidLen = std::min(static_cast<size_t>(info.ssid_len), sizeof(ssid) - 1);
  memcpy(ssid, info.ssid, ssidLen);
  ssid[ssidLen] = '\0';

  OS_LOGI(TAG, "Disconnected from network %s (" BSSID_FMT ")", ssid, BSSID_ARG(info.bssid));

  // Notify the frontend
  ScopedLock lock__(&s_networksMutex);
  auto it = findNetworkByBSSID(info.bssid);
  if (it != s_wifiNetworks.end()) {
    portalBroadcastNetworkEvent(Serialization::Types::WifiNetworkEventType::Disconnected, *it);
  } else {
    // Network not in scan results (forgotten or hidden); send minimal event
    WiFiNetwork net;
    strncpy(net.ssid, ssid, sizeof(net.ssid) - 1);
    memcpy(net.bssid, info.bssid, sizeof(net.bssid));
    portalBroadcastNetworkEvent(Serialization::Types::WifiNetworkEventType::Disconnected, net);
  }

  // Send error message for unexpected disconnects (not user-initiated, nor a background try for a hidden network)
  if (info.reason != WIFI_REASON_ASSOC_LEAVE && !quiet) {
    const char* friendlyReason = wifiDisconnectReason(info.reason);
    if (friendlyReason != nullptr) {
      portalBroadcastError(friendlyReason);
    } else {
      char reason[64];
      snprintf(reason, sizeof(reason), "Unknown WiFi error (code %d), please contact support", info.reason);
      portalBroadcastError(reason);
    }
  }
}

static void wifiEventHandler(void* arg, esp_event_base_t base, int32_t id, void* data)
{
  (void)arg;
  (void)base;

  switch (id) {
    case WIFI_EVENT_STA_CONNECTED:
      evWiFiConnected(*static_cast<const wifi_event_sta_connected_t*>(data));
      break;
    case WIFI_EVENT_STA_DISCONNECTED:
      evWiFiDisconnected(*static_cast<const wifi_event_sta_disconnected_t*>(data));
      break;
    default:
      break;
  }
}
static void ipEventHandler(void* arg, esp_event_base_t base, int32_t id, void* data)
{
  (void)arg;
  (void)base;

  switch (id) {
    case IP_EVENT_STA_GOT_IP:
      evWiFiGotIP(*static_cast<const ip_event_got_ip_t*>(data));
      break;
    case IP_EVENT_GOT_IP6:
      evWiFiGotIP6(*static_cast<const ip_event_got_ip6_t*>(data));
      break;
    default:
      break;
  }
}

static void evWiFiScanStatusChanged(OpenShock::WiFiScanStatus status)
{
  ScopedLock lock__(&s_networksMutex);

  // Once a scan completed, remove any networks that have not been seen in the last 3. Its results are already in, which
  // reset the count of those it saw. A scan that failed or was aborted says nothing about what is in range.
  if (status == OpenShock::WiFiScanStatus::Completed) {
    std::vector<WiFiNetwork> lostNetworks;
    for (auto it = s_wifiNetworks.begin(); it != s_wifiNetworks.end();) {
      if (++it->scansMissed > 3) {
        OS_LOGV(TAG, "Network %s (" BSSID_FMT ") has not been seen in 3 scans, removing from list", it->ssid, BSSID_ARG(it->bssid));
        lostNetworks.push_back(std::move(*it));
        it = s_wifiNetworks.erase(it);
      } else {
        ++it;
      }
    }
    // One message for all of them rather than one per network
    if (!lostNetworks.empty()) {
      portalBroadcastNetworksEvent(Serialization::Types::WifiNetworkEventType::Lost, lostNetworks);
    }
  }

  // If the scan completed, sort the networks by RSSI
  if (status == OpenShock::WiFiScanStatus::Completed || status == OpenShock::WiFiScanStatus::Aborted || status == OpenShock::WiFiScanStatus::Error) {
    // Sort the networks by RSSI
    std::sort(s_wifiNetworks.begin(), s_wifiNetworks.end(), [](const WiFiNetwork& a, const WiFiNetwork& b) { return a.rssi > b.rssi; });
  }

  // Send the scan status changed event
  if (AppHooks::CaptivePortalIsRunning()) {
    Serialization::Local::SerializeWiFiScanStatusChangedEvent(status, AppHooks::CaptivePortalBroadcastMessageBIN);
  }
}
static void evWiFiNetworksDiscovery(const std::vector<const wifi_ap_record_t*>& records)
{
  ScopedLock lock__(&s_networksMutex);

  std::vector<WiFiNetwork> updatedNetworks;
  std::vector<WiFiNetwork> discoveredNetworks;

  for (const wifi_ap_record_t* record : records) {
    uint8_t credsId = Config::GetWiFiCredentialsIDbySSID(reinterpret_cast<const char*>(record->ssid));

    auto it = findNetworkByBSSID(record->bssid);
    if (it != s_wifiNetworks.end()) {
      // Update the network. A hidden one keeps the name it was joined by.
      if (record->ssid[0] != '\0') {
        memcpy(it->ssid, record->ssid, sizeof(it->ssid));
      } else {
        credsId = Config::GetWiFiCredentialsIDbySSID(it->ssid);
      }
      it->channel       = record->primary;
      it->rssi          = record->rssi;
      it->authMode      = record->authmode;
      it->credentialsID = credsId;  // TODO: I don't understand why I need to set this here, but it seems to fix a bug where the credentials ID is not set correctly
      it->scansMissed   = 0;

      updatedNetworks.push_back(*it);
      OS_LOGV(TAG, "Updated network %s (" BSSID_FMT ") with new scan info", it->ssid, BSSID_ARG(it->bssid));

      continue;
    }

    WiFiNetwork network(record->ssid, record->bssid, record->primary, record->rssi, record->authmode, credsId);

    discoveredNetworks.push_back(network);
    OS_LOGV(TAG, "Discovered new network %s (" BSSID_FMT ")", network.ssid, BSSID_ARG(network.bssid));

    // Insert the network into the list of networks sorted by RSSI
    s_wifiNetworks.insert(std::lower_bound(s_wifiNetworks.begin(), s_wifiNetworks.end(), network, [](const WiFiNetwork& a, const WiFiNetwork& b) { return a.rssi > b.rssi; }), std::move(network));
  }

  if (!updatedNetworks.empty()) {
    portalBroadcastNetworksEvent(Serialization::Types::WifiNetworkEventType::Updated, updatedNetworks);
  }
  if (!discoveredNetworks.empty()) {
    portalBroadcastNetworksEvent(Serialization::Types::WifiNetworkEventType::Discovered, discoveredNetworks);
  }
}

static bool tryConnect()
{
  std::optional<Config::WiFiCredentials> creds;
  uint8_t channel = 0;
  bool hidden     = false;

  // Select the target network, validate it and mark it as attempted under lock, then release before connecting
  {
    ScopedLock lock__(&s_networksMutex);

    uint8_t preferredId = s_preferredCredentialsID.exchange(0, std::memory_order_relaxed);
    if (preferredId != 0) {
      creds = Config::TryGetWiFiCredentialsByID(preferredId);
      if (!creds) {
        OS_LOGE(TAG, "Failed to find credentials with ID %u", preferredId);
        return false;
      }
      auto scannedChannel = prepareConnectAttempt(creds->ssid, creds->authMode);
      if (!scannedChannel) {
        return false;
      }
      channel = *scannedChannel;
    } else if (s_autoConnectHold.load(std::memory_order_relaxed)) {
      return false;
    } else {
      // A rejected network is backed off, so each round has fewer candidates
      while ((creds = getNextWiFiNetwork())) {
        if (auto scannedChannel = prepareConnectAttempt(creds->ssid, creds->authMode)) {
          channel = *scannedChannel;
          break;
        }
      }
      if (!creds) {
        creds  = getNextHiddenNetwork();
        hidden = true;
        if (!creds) {
          return false;
        }
      }
    }
  }

  s_hiddenConnect.store(hidden, std::memory_order_relaxed);
  bool started = connectWiFi(creds->ssid, creds->password, creds->authMode, creds->HasPinnedBSSID() ? creds->bssid.data() : nullptr, channel);

  // A Disconnect() since the check above came too early to stop this connect
  if (started && s_autoConnectHold.load(std::memory_order_relaxed)) {
    esp_wifi_disconnect();
  }
  return started;
}

// Published once the update task exists; wakes before that are no-ops and its 1 s poll picks the work up
static std::atomic<TaskHandle_t> s_updateTask = nullptr;

static void wakeUpdateTask()
{
  if (TaskHandle_t task = s_updateTask.load(std::memory_order_acquire); task != nullptr) {
    TaskUtils::Notify(task);
  }
}

static void wifimanagerUpdateTask(void*)
{
  int64_t lastScanRequest = 0;
  while (true) {
    WiFiScanManager::ProcessEvents();

    if (s_wifiState.load(std::memory_order_relaxed) == WiFiState::Disconnected && !WiFiScanManager::IsScanning()) {
      if (!tryConnect()) {
        int64_t now = OpenShock::millis();
        if (lastScanRequest == 0 || now - lastScanRequest > CONFIG_OPENSHOCK_WIFI_AUTOSCAN_INTERVAL_MS) {  // Auto-scan at boot and then periodically
          lastScanRequest = now;

          OS_LOGV(TAG, "No networks to connect to, starting scan...");
          WiFiScanManager::StartScan();
        }
      }
    }
    TaskUtils::WaitForNotify(pdMS_TO_TICKS(1000));
  }
}

bool WiFiManager::Init()
{
  esp_err_t err;

  // Bring up the network stack that Arduino's WiFi class used to init implicitly.
  // The default event loop already exists (Events::Init runs earlier in main).
  err = esp_netif_init();
  if (err != ESP_OK) {
    OS_LOGE(TAG, "esp_netif_init failed: %s", esp_err_to_name(err));
    return false;
  }

  s_staNetif = esp_netif_create_default_wifi_sta();
  if (s_staNetif == nullptr) {
    OS_LOGE(TAG, "Failed to create default STA netif");
    return false;
  }

  wifi_init_config_t initConfig = WIFI_INIT_CONFIG_DEFAULT();
  err                           = esp_wifi_init(&initConfig);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(err));
    return false;
  }

  // Config owns our credentials; don't let esp_wifi persist/auto-connect from NVS.
  esp_wifi_set_storage(WIFI_STORAGE_RAM);

  err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifiEventHandler, nullptr);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register WIFI_EVENT handler: %s", esp_err_to_name(err));
    return false;
  }
  err = esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, ipEventHandler, nullptr);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register IP_EVENT handler: %s", esp_err_to_name(err));
    return false;
  }

  WiFiScanManager::RegisterStatusChangedHandler(evWiFiScanStatusChanged);
  WiFiScanManager::RegisterNetworksDiscoveredHandler(evWiFiNetworksDiscovery);

  if (!WiFiScanManager::Init(wakeUpdateTask)) {
    OS_LOGE(TAG, "Failed to initialize WiFiScanManager");
    return false;
  }

  const std::string hostname = Config::GetWiFiHostname();  // Normalize keeps it valid

  err = esp_wifi_set_mode(WIFI_MODE_STA);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "esp_wifi_set_mode failed: %s", esp_err_to_name(err));
    return false;
  }

  err = esp_wifi_start();
  if (err != ESP_OK) {
    OS_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
    return false;
  }

  esp_netif_set_hostname(s_staNetif, hostname.c_str());

  TaskHandle_t updateTask = nullptr;
  if (TaskUtils::TaskCreateUniversal(wifimanagerUpdateTask, TAG, CONFIG_OPENSHOCK_WIFI_TASK_STACK_SIZE, nullptr, CONFIG_OPENSHOCK_WIFI_TASK_PRIORITY, &updateTask, 1) != pdPASS) {  // TODO: Re-profile stack usage
    OS_LOGE(TAG, "Failed to create WiFiManager update task");
    return false;
  }
  s_updateTask.store(updateTask, std::memory_order_release);

  return true;
}

// Hands the connection to the update task, which validates auth mode / BSSID pin and owns the WiFi state.
static void requestConnect(uint8_t credentialsId)
{
  s_autoConnectHold.store(false, std::memory_order_relaxed);
  s_preferredCredentialsID.store(credentialsId, std::memory_order_relaxed);
  if (s_wifiState.load(std::memory_order_relaxed) != WiFiState::Disconnected) {
    esp_wifi_disconnect();
  }
}

// Save() and Forget() hold s_networksMutex only to read or update s_wifiNetworks, never across the config flash write
// or esp_wifi calls: the event-loop handlers take it too.

bool WiFiManager::Save(const char* ssid, std::string_view password, bool connect, wifi_auth_mode_t authMode)
{
  OS_LOGV(TAG, "Saving network %s (connect=%s)", ssid, connect ? "true" : "false");

  // Prefer the scanned auth mode (more reliable than user-provided)
  std::optional<wifi_auth_mode_t> scannedAuthMode;
  {
    ScopedLock lock__(&s_networksMutex);
    auto it = findNetworkBySSID(ssid);
    if (it != s_wifiNetworks.end()) {
      scannedAuthMode = it->authMode;
    }
  }

  if (!scannedAuthMode) {
    // Network not in scan results (hidden or out of range); save credentials directly
    OS_LOGI(TAG, "Network %s not in scan results, saving credentials directly", ssid);
  }

  uint8_t id = Config::AddWiFiCredentials(ssid, password, scannedAuthMode.value_or(authMode));
  if (id == 0) {
    portalBroadcastError("too_many_credentials");
    return false;
  }

  // Tag every scanned entry (one per BSSID) and report one of them; the network may have dropped out meanwhile
  std::optional<WiFiNetwork> saved;
  {
    ScopedLock lock__(&s_networksMutex);
    s_hiddenSchedule.reset(id);  // The id may have belonged to another network, or the password changed
    for (auto& net : s_wifiNetworks) {
      if (strcmp(net.ssid, ssid) == 0) {
        net.credentialsID = id;
        if (!saved) {
          saved = net;
        }
      }
    }
  }

  if (!saved) {
    // Minimal WiFiNetwork for the UI
    saved.emplace();
    strncpy(saved->ssid, ssid, sizeof(saved->ssid) - 1);
    saved->authMode      = authMode != WIFI_AUTH_MAX ? authMode : WIFI_AUTH_OPEN;
    saved->credentialsID = id;
  }
  portalBroadcastNetworkEvent(Serialization::Types::WifiNetworkEventType::Saved, *saved);

  if (connect) {
    requestConnect(id);
  }

  return true;
}

bool WiFiManager::Forget(const char* ssid)
{
  OS_LOGV(TAG, "Forgetting network %s", ssid);

  auto creds = Config::TryGetWiFiCredentialsBySSID(ssid);
  if (!creds) {
    OS_LOGE(TAG, "Failed to find credentials for network %s", ssid);
    return false;
  }

  // Remove first: a connect already under way then finds no credentials when it lands and drops the link itself
  // (see evWiFiConnected), so there is no window to connect to the forgotten network.
  if (!Config::RemoveWiFiCredentials(creds->id)) {
    OS_LOGE(TAG, "Failed to remove credentials for network %s", ssid);
    return false;
  }

  std::optional<WiFiNetwork> removed;
  bool connected;
  {
    // evWiFiConnected sets s_connectedCredentialsID under this lock, so this sees either its id or its disconnect
    ScopedLock lock__(&s_networksMutex);
    for (auto& net : s_wifiNetworks) {
      if (net.credentialsID == creds->id) {
        net.credentialsID = 0;
        if (!removed) {
          removed = net;
        }
      }
    }
    connected = s_connectedCredentialsID.load(std::memory_order_relaxed) == creds->id;
  }

  if (connected) {
    esp_wifi_disconnect();  // Not Disconnect(): other saved networks may be joined instead
  }

  if (!removed) {
    // Minimal WiFiNetwork for the UI
    removed.emplace();
    strncpy(removed->ssid, ssid, sizeof(removed->ssid) - 1);
  }
  portalBroadcastNetworkEvent(Serialization::Types::WifiNetworkEventType::Removed, *removed);

  return true;
}

bool WiFiManager::RefreshNetworkCredentials()
{
  OS_LOGV(TAG, "Refreshing network credentials");

  ScopedLock lock__(&s_networksMutex);

  // The ids may belong to other networks now, or the passwords have changed
  for (const auto& creds : Config::GetWiFiCredentials()) {
    s_hiddenSchedule.reset(creds.id);
  }

  for (auto& net : s_wifiNetworks) {
    net.credentialsID = Config::GetWiFiCredentialsIDbySSID(net.ssid);
    if (net.credentialsID != 0) {
      OS_LOGV(TAG, "Found credentials for network %s (" BSSID_FMT ")", net.ssid, BSSID_ARG(net.bssid));
    } else {
      OS_LOGV(TAG, "Failed to find credentials for network %s (" BSSID_FMT ")", net.ssid, BSSID_ARG(net.bssid));
    }
  }

  // Networks set after a manual disconnect are there to be joined. Last, once every entry has its new id.
  s_autoConnectHold.store(false, std::memory_order_relaxed);

  return true;
}

bool WiFiManager::IsSaved(const char* ssid)
{
  return isSaved([ssid](const Config::WiFiCredentials& creds) { return creds.ssid == ssid; });
}

bool WiFiManager::Connect(const char* ssid)
{
  auto creds = Config::TryGetWiFiCredentialsBySSID(ssid);
  if (!creds) {
    OS_LOGE(TAG, "Failed to find credentials for network %s", ssid);
    return false;
  }

  s_autoConnectHold.store(false, std::memory_order_relaxed);

  if (s_connectedCredentialsID.load(std::memory_order_relaxed) != creds->id) {
    // Preference first: the update task may reconnect as soon as the DISCONNECTED event lands
    s_preferredCredentialsID.store(creds->id, std::memory_order_relaxed);
    esp_wifi_disconnect();
    return true;
  }

  if (s_wifiState.load(std::memory_order_relaxed) == WiFiState::Disconnected) {
    s_preferredCredentialsID.store(creds->id, std::memory_order_relaxed);
  }

  // Already connected to this network, or reconnecting; either way, success
  return true;
}

void WiFiManager::Disconnect()
{
  s_autoConnectHold.store(true, std::memory_order_relaxed);
  s_preferredCredentialsID.store(0, std::memory_order_relaxed);
  esp_wifi_disconnect();
}

bool WiFiManager::IsConnected()
{
  return s_wifiState.load(std::memory_order_relaxed) == WiFiState::Connected;
}
bool WiFiManager::GetConnectedNetwork(OpenShock::WiFiNetwork& network)
{
  uint8_t connectedId = s_connectedCredentialsID.load(std::memory_order_relaxed);

  if (connectedId != 0) {
    ScopedLock lock__(&s_networksMutex);

    // Match the associated BSSID: several APs (mesh, 2.4/5 GHz) can share one set of credentials
    auto it = findNetworkByBSSID(s_connectedBSSID);
    if (it != s_wifiNetworks.end()) {
      network = *it;
      return true;
    }
  }

  if (!IsConnected()) {
    return false;
  }

  // The connected network is not in the scan results (e.g. connected on boot before any scan), so query the AP directly
  auto apNetwork = getConnectedAPNetwork(connectedId);
  if (!apNetwork) {
    return false;
  }

  network = std::move(*apNetwork);
  return true;
}

bool WiFiManager::GetIPAddress(char* ipAddress)
{
  if (!IsConnected()) {
    return false;
  }

  esp_netif_ip_info_t ipInfo;
  if (s_staNetif == nullptr || esp_netif_get_ip_info(s_staNetif, &ipInfo) != ESP_OK) {
    return false;
  }

  uint8_t ip[4];
  memcpy(ip, &ipInfo.ip.addr, sizeof(ip));
  snprintf(ipAddress, 16, IPV4ADDR_FMT, IPV4ADDR_ARG(ip));  // "255.255.255.255" + NUL

  return true;
}

std::vector<WiFiNetwork> WiFiManager::GetDiscoveredWiFiNetworks()
{
  ScopedLock lock__(&s_networksMutex);
  return s_wifiNetworks;
}
