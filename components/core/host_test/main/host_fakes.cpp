// The simulated hub described in host_fakes.h. The ESP-IDF APIs are ESP-IDF's own CMock mocks with the callbacks below
// installed; what core calls in OpenShock's other modules is a plain fake definition.
#include "host_fakes.h"

#include "unity.h"

#include "AppHooks.h"
#include "BackendConfig.h"
#include "CommandHandler.h"
#include "estop/EStopConfig.h"
#include "events/Events.h"
#include "GatewayClient.h"
#include "GatewayConnectionManager.h"
#include "OtaUpdateConfig.h"
#include "radio/RFConfig.h"
#include "util/TaskUtils.h"
#include "visual/VisualStateManager.h"
#include "wifi/AccessPoint.h"
#include "wifi/WiFiConfig.h"
#include "wifi/WiFiManager.h"

#include <esp_eth.h>

// CMock generates C headers without C++ linkage guards.
extern "C" {
#include "Mockesp_event.h"
#include "Mockesp_netif.h"
#include "Mockesp_timer.h"
#include "Mockesp_wifi.h"
#include "Mockesp_wifi_default.h"
#include "Mockqueue.h"
#include "Mocktask.h"
}

#include <algorithm>
#include <cstring>
#include <deque>
#include <iterator>
#include <optional>
#include <utility>

// The mocks declare the first two, esp_eth has no linux port
ESP_EVENT_DEFINE_BASE(WIFI_EVENT);
ESP_EVENT_DEFINE_BASE(IP_EVENT);
ESP_EVENT_DEFINE_BASE(ETH_EVENT);

namespace Local = OpenShock::Serialization::Local;

namespace {
  struct Handler {
    esp_event_base_t base;
    int32_t id;
    esp_event_handler_t fn;
    void* arg;
  };
  struct Event {
    esp_event_base_t base;
    int32_t id;
    std::vector<uint8_t> data;
  };
  struct Netif {
    const char* key;
    int dns     = 0;  // The server its last lease brought
    uint32_t ip = 0;
    bool up     = false;
  };
  // Behind a SimpleMutex's QueueHandle_t
  struct Mutex {
    bool held = false;
  };
  // Thrown out of the WiFi task's wait to end a RunWiFiTask()
  struct TaskBlocked { };

  std::vector<Handler> s_handlers;
  std::deque<Event> s_events;

  Netif s_sta {.key = "WIFI_STA_DEF"};
  Netif s_eth {.key = "ETH_DEF"};

  wifi_sta_config_t s_staConfig = {};
  std::optional<HostFake::AccessPoint> s_associated;
  std::vector<wifi_ap_record_t> s_scanResults;

  TaskFunction_t s_wifiTask = nullptr;
  int s_passes              = 0;

  esp_netif_t* handleOf(Netif& netif)
  {
    return reinterpret_cast<esp_netif_t*>(&netif);
  }
  Netif& netifOf(esp_netif_t* handle)
  {
    return *reinterpret_cast<Netif*>(handle);
  }

  wifi_ap_record_t recordOf(const HostFake::AccessPoint& ap)
  {
    wifi_ap_record_t record = {};
    if (!ap.hidden) {
      std::memcpy(record.ssid, ap.ssid.data(), ap.ssid.size());
    }
    std::memcpy(record.bssid, ap.bssid.data(), ap.bssid.size());
    record.primary  = 6;
    record.rssi     = ap.rssi;
    record.authmode = WIFI_AUTH_WPA2_PSK;
    return record;
  }

  void postDisconnected(std::string_view ssid, const HostFake::Bssid& bssid, uint8_t reason)
  {
    wifi_event_sta_disconnected_t event = {};
    std::memcpy(event.ssid, ssid.data(), ssid.size());
    event.ssid_len = static_cast<uint8_t>(ssid.size());
    std::memcpy(event.bssid, bssid.data(), bssid.size());
    event.reason = reason;
    HostFake::Post(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &event, sizeof(event));
  }

  void lease(Netif& netif, int32_t eventId, int dns)
  {
    netif.dns = dns;
    netif.ip  = 0x0201A8C0;  // 192.168.1.2

    ip_event_got_ip_t event = {};
    event.esp_netif         = handleOf(netif);
    event.ip_info.ip.addr   = netif.ip;
    HostFake::Post(IP_EVENT, eventId, &event, sizeof(event));
  }

  // esp_netif's glue: a link coming up starts DHCP, which empties lwIP's one DNS server list
  void startDhcp(void* arg, esp_event_base_t, int32_t, void*)
  {
    auto& netif         = *static_cast<Netif*>(arg);
    netif.up            = true;
    netif.ip            = 0;
    HostFake::GlobalDns = 0;
  }

  // And a link going down stops it, giving up the address
  void stopDhcp(void* arg, esp_event_base_t, int32_t, void*)
  {
    auto& netif = *static_cast<Netif*>(arg);
    if (&netif == &s_eth && HostFake::OnEthernetDown) {
      std::exchange(HostFake::OnEthernetDown, nullptr)();
    }
    netif.up = false;
    netif.ip = 0;
  }
}  // namespace

namespace HostFake {
  int64_t Now        = 1'000'000;
  bool FailEventPost = false;

  std::vector<AccessPoint> Air;
  std::vector<std::string> Connects;
  int Disconnects    = 0;
  int Scans          = 0;
  bool FailScanStart = false;
  bool FailScan      = false;
  std::function<void()> OnWiFiSetConfig;

  std::function<void()> OnEthernetDown;
  std::vector<IpEvent> IpEvents;
  int GlobalDns = 0;
  std::string DefaultNetif;

  std::vector<OpenShock::Config::WiFiCredentials> Credentials;
  std::string AuthToken;
  bool FailTokenSave = false;

  int HubInfoCode   = 200;
  int AssignLcgCode = 200;
  std::vector<std::string> HubInfos;
  std::vector<std::string> Assigns;
  std::function<void()> OnAssignLcg;
  int LiveClients     = 0;
  int GatewayConnects = 0;

  std::vector<Message> Portal;
  std::vector<uint16_t> Commands;

  void Reset()
  {
    FailEventPost   = false;
    FailScanStart   = false;
    FailScan        = false;
    FailTokenSave   = false;
    OnWiFiSetConfig = nullptr;
    OnEthernetDown  = nullptr;
    OnAssignLcg     = nullptr;
    HubInfoCode     = 200;
    AssignLcgCode   = 200;

    RunEvents();
    EthernetLink(false);
    DropWiFi();
    RunEvents();

    // A successful connection clears the retry throttling, and Connect() lifts the hold of a Disconnect()
    Now += 3'600'000;
    Credentials.clear();
    Credentials.emplace_back(1, "reset", "password");
    Air.clear();
    Air.push_back({
      .ssid = "reset", .bssid = {0xEE, 0, 0, 0, 0, 0xEE}
    });
    OpenShock::WiFiManager::Connect("reset");
    RunWiFiTask(2);
    TEST_ASSERT_EQUAL_STRING("reset", ConnectedSSID().c_str());

    // Then three scans without it (or anything else) drop every network
    Credentials.clear();
    Air.clear();
    DropWiFi();
    RunEvents();
    for (int i = 0; i < 3; ++i) {
      RunWiFiTask(2);
    }
    TEST_ASSERT_TRUE(OpenShock::WiFiManager::GetDiscoveredWiFiNetworks().empty());

    OpenShock::GatewayConnectionManager::SetAuthToken("");
    OpenShock::GatewayConnectionManager::Update();
    RunEvents();
    TEST_ASSERT_EQUAL(0, LiveClients);

    s_sta     = {.key = s_sta.key};
    s_eth     = {.key = s_eth.key};
    GlobalDns = 0;
    DefaultNetif.clear();
    Connects.clear();
    Disconnects = 0;
    Scans       = 0;
    HubInfos.clear();
    Assigns.clear();
    GatewayConnects = 0;
    Portal.clear();
    Commands.clear();
  }

  void Post(esp_event_base_t base, int32_t id, const void* data, size_t size)
  {
    const auto* bytes = static_cast<const uint8_t*>(data);
    s_events.push_back({.base = base, .id = id, .data = std::vector<uint8_t>(bytes, bytes + size)});
  }

  void DropEvents()
  {
    s_events.clear();
  }

  void RunEvents()
  {
    while (!s_events.empty()) {
      Event event = std::move(s_events.front());
      s_events.pop_front();
      // esp_event runs a base's ESP_EVENT_ANY_ID handlers before those of the event itself
      for (int32_t id : {static_cast<int32_t>(ESP_EVENT_ANY_ID), event.id}) {
        for (const Handler& handler : s_handlers) {
          if (handler.base == event.base && handler.id == id) {
            handler.fn(handler.arg, event.base, event.id, event.data.empty() ? nullptr : event.data.data());
          }
        }
      }
    }
  }

  void RunWiFiTask(int passes)
  {
    s_passes = passes;
    try {
      s_wifiTask(nullptr);
    }
    catch (const TaskBlocked&) {
    }
  }

  std::string ConnectedSSID()
  {
    return s_associated ? s_associated->ssid : std::string();
  }

  void DropWiFi()
  {
    if (s_associated) {
      postDisconnected(s_associated->ssid, s_associated->bssid, WIFI_REASON_BEACON_TIMEOUT);
      s_associated.reset();
    }
  }

  void WiFiLease(int dns)
  {
    lease(s_sta, IP_EVENT_STA_GOT_IP, dns);
  }

  void StartNetifHandlers()
  {
    s_handlers.push_back({.base = WIFI_EVENT, .id = WIFI_EVENT_STA_CONNECTED, .fn = startDhcp, .arg = &s_sta});
    s_handlers.push_back({.base = WIFI_EVENT, .id = WIFI_EVENT_STA_DISCONNECTED, .fn = stopDhcp, .arg = &s_sta});
    s_handlers.push_back({.base = WIFI_EVENT, .id = WIFI_EVENT_STA_STOP, .fn = stopDhcp, .arg = &s_sta});
    s_handlers.push_back({.base = ETH_EVENT, .id = ETHERNET_EVENT_CONNECTED, .fn = startDhcp, .arg = &s_eth});
    s_handlers.push_back({.base = ETH_EVENT, .id = ETHERNET_EVENT_DISCONNECTED, .fn = stopDhcp, .arg = &s_eth});
  }

  void EthernetLink(bool up)
  {
    Post(ETH_EVENT, up ? ETHERNET_EVENT_CONNECTED : ETHERNET_EVENT_DISCONNECTED);
  }

  void EthernetLease(int dns)
  {
    lease(s_eth, IP_EVENT_ETH_GOT_IP, dns);
  }

  void ExpireLease(const char* ifkey)
  {
    (std::strcmp(ifkey, s_eth.key) == 0 ? s_eth : s_sta).ip = 0;
  }

  void RenewLease(const char* ifkey, int dns)
  {
    (std::strcmp(ifkey, s_eth.key) == 0 ? s_eth : s_sta).dns = dns;
  }

  std::vector<NetworkEvent> NetworkEvents(OpenShock::Serialization::Types::WifiNetworkEventType type)
  {
    std::vector<NetworkEvent> events;
    for (const Message& message : Portal) {
      const auto* event = message.get()->payload_as_WifiNetworkEvent();
      if (event == nullptr || event->event_type() != type) {
        continue;
      }
      for (const auto* network : *event->networks()) {
        events.push_back({.type = type, .ssid = network->ssid()->str(), .saved = network->saved()});
      }
    }
    return events;
  }

  int CountPortal(Local::HubToLocalMessagePayload type)
  {
    return static_cast<int>(std::ranges::count_if(Portal, [type](const Message& message) { return message.get()->payload_type() == type; }));
  }
}  // namespace HostFake

using namespace HostFake;

// --- FreeRTOS (tools/mocks/freertos) ---

static QueueHandle_t fakeCreateMutexStatic(const uint8_t, StaticQueue_t*, int)
{
  return reinterpret_cast<QueueHandle_t>(new Mutex);
}

// Everything runs on the test thread, so waiting for a held mutex would deadlock on the device
static BaseType_t fakeSemaphoreTake(QueueHandle_t handle, TickType_t, int)
{
  auto* mutex = reinterpret_cast<Mutex*>(handle);
  if (mutex->held) {
    TEST_FAIL_MESSAGE("Taking a mutex this task already holds would deadlock");
  }
  mutex->held = true;
  return pdTRUE;
}

static BaseType_t fakeSemaphoreGive(QueueHandle_t handle, const void* const, TickType_t, const BaseType_t, int)
{
  auto* mutex = reinterpret_cast<Mutex*>(handle);
  if (!mutex->held) {
    return pdFALSE;
  }
  mutex->held = false;
  return pdTRUE;
}

static void fakeQueueDelete(QueueHandle_t handle, int)
{
  delete reinterpret_cast<Mutex*>(handle);
}

static BaseType_t fakeNotify(TaskHandle_t, UBaseType_t, uint32_t, eNotifyAction, uint32_t*, int)
{
  return pdPASS;  // RunWiFiTask() decides when the task runs
}

// The end of a pass of the WiFi task: the events it caused happen, and its poll interval goes by
static uint32_t fakeNotifyTake(UBaseType_t, BaseType_t, TickType_t ticks, int)
{
  RunEvents();
  Now += static_cast<int64_t>(ticks) * portTICK_PERIOD_MS;
  if (--s_passes <= 0) {
    throw TaskBlocked {};
  }
  return 0;
}

static TickType_t fakeGetTickCount(int)
{
  return static_cast<TickType_t>(Now / portTICK_PERIOD_MS);
}

BaseType_t OpenShock::TaskUtils::TaskCreateUniversal(TaskFunction_t fn, const char* const, const uint32_t, void* const, UBaseType_t, TaskHandle_t* const createdTask, const BaseType_t)
{
  s_wifiTask   = fn;
  *createdTask = reinterpret_cast<TaskHandle_t>(&s_wifiTask);
  return pdPASS;
}

static int64_t fakeTimerGetTime(int)
{
  return Now * 1000;
}

// --- esp_event ---

static esp_err_t fakeHandlerRegister(esp_event_base_t base, int32_t id, esp_event_handler_t fn, void* arg, int)
{
  s_handlers.push_back({.base = base, .id = id, .fn = fn, .arg = arg});
  return ESP_OK;
}

static esp_err_t fakeEventPost(esp_event_base_t base, int32_t id, const void* data, size_t size, TickType_t, int)
{
  if (FailEventPost) {
    return ESP_ERR_TIMEOUT;
  }
  if (base == OPENSHOCK_EVENTS && (id == OPENSHOCK_EVENT_NETWORK_UP || id == OPENSHOCK_EVENT_NETWORK_DOWN || id == OPENSHOCK_EVENT_NETWORK_GOT_IP)) {
    IpEvents.push_back({.id = id, .iface = static_cast<const openshock_network_event_t*>(data)->iface});
  }
  Post(base, id, data, size);
  return ESP_OK;
}

// --- esp_netif ---

static esp_netif_t* fakeGetHandle(const char* key, int)
{
  for (Netif* netif : {&s_sta, &s_eth}) {
    if (std::strcmp(netif->key, key) == 0) {
      return handleOf(*netif);
    }
  }
  return nullptr;
}

// With CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF: the interface's own servers become lwIP's
static esp_err_t fakeSetDefaultNetif(esp_netif_t* handle, int)
{
  DefaultNetif = netifOf(handle).key;
  GlobalDns    = netifOf(handle).dns;
  return ESP_OK;
}

static esp_err_t fakeGetIpInfo(esp_netif_t* handle, esp_netif_ip_info_t* info, int)
{
  *info         = {};
  info->ip.addr = netifOf(handle).ip;
  return ESP_OK;
}

static bool fakeIsNetifUp(esp_netif_t* handle, int)
{
  return netifOf(handle).up;
}

static esp_netif_t* fakeCreateSta(int)
{
  return handleOf(s_sta);
}

// --- esp_wifi ---

static esp_err_t fakeSetConfig(wifi_interface_t, wifi_config_t* config, int)
{
  s_staConfig = config->sta;
  if (OnWiFiSetConfig) {
    std::exchange(OnWiFiSetConfig, nullptr)();
  }
  return ESP_OK;
}

static esp_err_t fakeConnect(int)
{
  const char* name = reinterpret_cast<const char*>(s_staConfig.ssid);
  const std::string ssid(name, strnlen(name, sizeof(s_staConfig.ssid)));
  Connects.push_back(ssid);

  auto ap = std::ranges::find(Air, ssid, &AccessPoint::ssid);
  if (ap == Air.end()) {
    postDisconnected(ssid, {}, WIFI_REASON_NO_AP_FOUND);
    return ESP_OK;
  }
  s_associated = *ap;

  wifi_event_sta_connected_t event = {};
  std::memcpy(event.ssid, ssid.data(), ssid.size());
  event.ssid_len = static_cast<uint8_t>(ssid.size());
  std::memcpy(event.bssid, ap->bssid.data(), ap->bssid.size());
  event.channel  = 6;
  event.authmode = WIFI_AUTH_WPA2_PSK;
  Post(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &event, sizeof(event));
  return ESP_OK;
}

static esp_err_t fakeDisconnect(int)
{
  ++Disconnects;
  if (s_associated) {
    postDisconnected(s_associated->ssid, s_associated->bssid, WIFI_REASON_ASSOC_LEAVE);
    s_associated.reset();
  }
  return ESP_OK;
}

static esp_err_t fakeGetApInfo(wifi_ap_record_t* record, int)
{
  if (!s_associated) {
    return ESP_ERR_WIFI_NOT_CONNECT;
  }
  *record = recordOf(*s_associated);
  return ESP_OK;
}

static esp_err_t fakeScanStart(const wifi_scan_config_t*, bool, int)
{
  if (FailScanStart) {
    return ESP_ERR_WIFI_STATE;
  }
  ++Scans;
  s_scanResults.clear();
  if (!FailScan) {
    std::ranges::transform(Air, std::back_inserter(s_scanResults), recordOf);
  }
  wifi_event_sta_scan_done_t event = {};
  event.status                     = FailScan ? 1 : 0;
  event.number                     = static_cast<uint8_t>(s_scanResults.size());
  Post(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, &event, sizeof(event));
  return ESP_OK;
}

// The stopped scan's own SCAN_DONE is the one already queued
static esp_err_t fakeScanStop(int)
{
  return ESP_OK;
}

static esp_err_t fakeScanGetNum(uint16_t* number, int)
{
  *number = static_cast<uint16_t>(s_scanResults.size());
  return ESP_OK;
}

static esp_err_t fakeScanGetRecords(uint16_t* number, wifi_ap_record_t* records, int)
{
  *number = std::min(*number, static_cast<uint16_t>(s_scanResults.size()));
  std::copy_n(s_scanResults.begin(), *number, records);
  s_scanResults.clear();
  return ESP_OK;
}

static esp_err_t fakeClearApList(int)
{
  s_scanResults.clear();
  return ESP_OK;
}

// Installed before any C++ static constructor runs: static SimpleMutexes create their semaphore in theirs.
__attribute__((constructor(101))) static void installMockCallbacks()
{
  xQueueCreateMutexStatic_Stub(fakeCreateMutexStatic);
  xQueueSemaphoreTake_Stub(fakeSemaphoreTake);
  xQueueGenericSend_Stub(fakeSemaphoreGive);
  vQueueDelete_Stub(fakeQueueDelete);
  xTaskGenericNotify_Stub(fakeNotify);
  ulTaskGenericNotifyTake_Stub(fakeNotifyTake);
  xTaskGetTickCount_Stub(fakeGetTickCount);

  esp_timer_get_time_Stub(fakeTimerGetTime);

  esp_event_handler_register_Stub(fakeHandlerRegister);
  esp_event_post_Stub(fakeEventPost);

  esp_netif_init_IgnoreAndReturn(ESP_OK);
  esp_netif_set_hostname_IgnoreAndReturn(ESP_OK);
  esp_netif_create_default_wifi_sta_Stub(fakeCreateSta);
  esp_netif_get_handle_from_ifkey_Stub(fakeGetHandle);
  esp_netif_set_default_netif_Stub(fakeSetDefaultNetif);
  esp_netif_get_ip_info_Stub(fakeGetIpInfo);
  esp_netif_is_netif_up_Stub(fakeIsNetifUp);

  esp_wifi_init_IgnoreAndReturn(ESP_OK);
  esp_wifi_set_storage_IgnoreAndReturn(ESP_OK);
  esp_wifi_set_mode_IgnoreAndReturn(ESP_OK);
  esp_wifi_set_ps_IgnoreAndReturn(ESP_OK);
  esp_wifi_start_IgnoreAndReturn(ESP_OK);
  esp_wifi_set_config_Stub(fakeSetConfig);
  esp_wifi_connect_Stub(fakeConnect);
  esp_wifi_disconnect_Stub(fakeDisconnect);
  esp_wifi_sta_get_ap_info_Stub(fakeGetApInfo);
  esp_wifi_scan_start_Stub(fakeScanStart);
  esp_wifi_scan_stop_Stub(fakeScanStop);
  esp_wifi_scan_get_ap_num_Stub(fakeScanGetNum);
  esp_wifi_scan_get_ap_records_Stub(fakeScanGetRecords);
  esp_wifi_clear_ap_list_Stub(fakeClearApList);
}

// --- Config ---

namespace OpenShock {
  std::vector<Config::WiFiCredentials> Config::GetWiFiCredentials()
  {
    return Credentials;
  }

  void Config::ForEachWiFiSsid(Util::FunctionRef<void(std::string_view ssid)> visit)
  {
    for (const auto& creds : Credentials) {
      visit(creds.ssid);
    }
  }

  uint8_t Config::GetWiFiCredentialsIDbySSID(std::string_view ssid)
  {
    auto it = std::ranges::find(Credentials, ssid, &WiFiCredentials::ssid);
    return it == Credentials.end() ? 0 : it->id;
  }

  std::optional<Config::WiFiCredentials> Config::TryGetWiFiCredentialsByID(uint8_t id)
  {
    auto it = std::ranges::find(Credentials, id, &WiFiCredentials::id);
    if (it == Credentials.end()) {
      return std::nullopt;
    }
    return *it;
  }

  uint8_t Config::AddWiFiCredentials(std::string_view ssid, std::string_view password, wifi_auth_mode_t authMode)
  {
    std::erase_if(Credentials, [ssid](const auto& creds) { return creds.ssid == ssid; });
    uint8_t id = 1;
    for (const auto& creds : Credentials) {
      id = std::max<uint8_t>(id, creds.id + 1);
    }
    Credentials.emplace_back(id, ssid, password, authMode);
    return id;
  }

  bool Config::RemoveWiFiCredentials(uint8_t id)
  {
    return std::erase_if(Credentials, [id](const auto& creds) { return creds.id == id; }) != 0;
  }

  std::string Config::GetWiFiHostname()
  {
    return "OpenShock";
  }
  std::string Config::GetWiFiAccessPointSSID()
  {
    return "OpenShock";
  }
  std::string Config::GetWiFiAccessPointPassword()
  {
    return {};
  }

  bool Config::HasBackendAuthToken()
  {
    return !AuthToken.empty();
  }
  std::string Config::GetBackendAuthToken()
  {
    return AuthToken;
  }
  bool Config::SetBackendAuthToken(std::string token)
  {
    if (FailTokenSave) {
      return false;
    }
    AuthToken = std::move(token);
    return true;
  }
  bool Config::ClearBackendAuthToken()
  {
    if (FailTokenSave) {
      return false;
    }
    AuthToken.clear();
    return true;
  }

  // Only the Ready message reads these
  Config::OtaUpdateConfig::OtaUpdateConfig()
    : isEnabled(true)
    , cdnDomain("firmware.openshock.org")
    , updateChannel(OtaUpdateChannel::Stable)
    , checkOnStartup(false)
    , checkPeriodically(false)
    , checkInterval(30)
    , allowBackendManagement(true)
    , requireManualApproval(false)
    , updateId(0)
    , updateStep(OtaUpdateStep::None)
  {
  }
  Config::OtaUpdateConfig Config::GetOtaUpdateConfig()
  {
    return {};
  }
  gpio_num_t Config::GetRFConfigTxPin()
  {
    return static_cast<gpio_num_t>(4);
  }
  Config::EStopConfig::EStopConfig()
    : enabled(false)
    , gpioPin(GPIO_NUM_NC)
    , latching(false)
  {
  }
  Config::EStopConfig Config::GetEStopConfig()
  {
    return {};
  }

  bool AccessPoint::IsDefaultSSID(std::string_view)
  {
    return true;
  }
  AccessPoint::Protection AccessPoint::ProtectionOf(std::string_view)
  {
    return Protection::Open;
  }
  std::string AccessPoint::DefaultSSID()
  {
    return "OpenShock_00:00:00:00:00:00";
  }

  // --- Portal, LED ---

  bool AppHooks::CaptivePortalIsRunning()
  {
    return true;
  }
  bool AppHooks::CaptivePortalBroadcastMessageBIN(std::span<const uint8_t> data)
  {
    flatbuffers::Verifier verifier(data.data(), data.size());
    TEST_ASSERT_TRUE_MESSAGE(Local::VerifyHubToLocalMessageBuffer(verifier), "Broadcast an invalid message");
    Portal.push_back({.data = std::vector<uint8_t>(data.begin(), data.end())});
    return true;
  }

  void VisualStateManager::SetScanningStarted()
  {
  }

  // --- Shocker commands ---

  bool CommandHandler::HandleCommand(ShockerModelType, uint16_t shockerId, ShockerCommandType, uint8_t, uint16_t)
  {
    Commands.push_back(shockerId);
    return true;
  }

  // --- Backend ---

  template<typename T>
  static HTTP::Response<T> respond(int code)
  {
    return {code == 200 ? HTTP::RequestResult::Success : HTTP::RequestResult::CodeRejected, code, {}};
  }

  HTTP::Response<Serialization::JsonAPI::AccountLinkResponse> HTTP::JsonAPI::LinkAccount(std::string_view)
  {
    auto response           = respond<Serialization::JsonAPI::AccountLinkResponse>(200);
    response.data.authToken = "linked";
    return response;
  }
  HTTP::Response<Serialization::JsonAPI::HubInfoResponse> HTTP::JsonAPI::GetHubInfo(const char* hubToken)
  {
    HubInfos.emplace_back(hubToken);
    return respond<Serialization::JsonAPI::HubInfoResponse>(HubInfoCode);
  }
  HTTP::Response<Serialization::JsonAPI::AssignLcgResponse> HTTP::JsonAPI::AssignLcg(const char* hubToken)
  {
    Assigns.emplace_back(hubToken);
    if (OnAssignLcg) {
      std::exchange(OnAssignLcg, nullptr)();
    }
    return respond<Serialization::JsonAPI::AssignLcgResponse>(AssignLcgCode);
  }

  // --- GatewayClient: connects at once and stays up until retired ---

  GatewayClient::GatewayClient(std::string_view)
    : m_client(nullptr)
    , m_wsTask(nullptr)
    , m_state(GatewayClientState::Disconnected)
    , m_lastPingTimestamp(0)
    , m_retired(false)
    , m_tls(nullptr)
    , m_wss(nullptr)
    , m_binReasmActive(false)
    , m_binReasmDiscard(false)
  {
    ++LiveClients;
  }
  GatewayClient::~GatewayClient()
  {
    --LiveClients;
  }
  void GatewayClient::connect(const char*, uint16_t, const char*)
  {
    if (m_retired) {
      return;
    }
    ++GatewayConnects;
    m_state = GatewayClientState::Connected;
  }
  bool GatewayClient::sendMessageTXT(std::string_view)
  {
    return true;
  }
  bool GatewayClient::sendMessageBIN(std::span<const uint8_t>)
  {
    return true;
  }
  void GatewayClient::retire()
  {
    m_retired = true;
    m_state   = GatewayClientState::Disconnected;
  }
  void GatewayClient::close()
  {
  }
  bool GatewayClient::loop()
  {
    return m_state != GatewayClientState::Disconnected;
  }
}  // namespace OpenShock
