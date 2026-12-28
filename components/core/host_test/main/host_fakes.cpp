// The simulated hub described in host_fakes.h. The ESP-IDF APIs are ESP-IDF's own CMock mocks with the callbacks below
// installed; what core calls in OpenShock's other modules is a plain fake definition.
#include "host_fakes.h"

#include "unity.h"

#include "events/Events.h"
#include "network/NetworkManager.h"
#include "wifi/WiFiManager.h"

#include <esp_eth.h>

// CMock generates C headers without C++ linkage guards.
extern "C" {
#include "Mockesp_event.h"
#include "Mockesp_netif.h"
#include "Mockesp_timer.h"
#include "Mockqueue.h"
#include "Mocktask.h"
}

#include <cstring>
#include <deque>
#include <utility>

ESP_EVENT_DEFINE_BASE(IP_EVENT);
ESP_EVENT_DEFINE_BASE(ETH_EVENT);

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
  std::vector<Handler> s_handlers;
  std::deque<Event> s_events;

  Netif s_sta {.key = "WIFI_STA_DEF"};
  Netif s_eth {.key = "ETH_DEF"};

  esp_netif_t* handleOf(Netif& netif)
  {
    return reinterpret_cast<esp_netif_t*>(&netif);
  }
  Netif& netifOf(esp_netif_t* handle)
  {
    return *reinterpret_cast<Netif*>(handle);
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

  std::function<void()> OnEthernetDown;
  std::vector<IpEvent> IpEvents;
  int GlobalDns = 0;
  std::string DefaultNetif;

  void Reset()
  {
    FailEventPost  = false;
    OnEthernetDown = nullptr;
    DropEvents();
    DropWiFi();
    EthernetLink(false);
    RunEvents();
    Now += 1000;
    OpenShock::NetworkManager::Update();
    RunEvents();
    IpEvents.clear();
    GlobalDns = 0;
    DefaultNetif.clear();
  }

  void Post(esp_event_base_t base, int32_t id, const void* data, size_t size)
  {
    const auto* bytes = static_cast<const uint8_t*>(data);
    Event event {.base = base, .id = id, .data = {}};
    if (size != 0) event.data.assign(bytes, bytes + size);
    s_events.push_back(std::move(event));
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

  static void wifiState(OpenShockWiFiState state)
  {
    esp_event_post(OPENSHOCK_EVENTS, OPENSHOCK_EVENT_WIFI_STATE_CHANGED, &state, sizeof(state), 0);
  }

  void JoinWiFi()
  {
    startDhcp(&s_sta, nullptr, 0, nullptr);
    wifiState(OPENSHOCK_WIFI_STATE_CONNECTED);
    RunEvents();
  }

  void DropWiFi()
  {
    stopDhcp(&s_sta, nullptr, 0, nullptr);
    wifiState(OPENSHOCK_WIFI_STATE_DISCONNECTED);
  }

  void WiFiLease(int dns)
  {
    s_sta.dns = dns;
    s_sta.ip  = 0x0201A8C0;
    wifiState(OPENSHOCK_WIFI_STATE_GOT_IP);
  }

  void StartNetifHandlers()
  {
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

}  // namespace HostFake

bool OpenShock::WiFiManager::IsConnected()
{
  return s_sta.up;
}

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

__attribute__((constructor(101))) static void installMockCallbacks()
{
  xQueueCreateMutexStatic_Stub(fakeCreateMutexStatic);
  xQueueSemaphoreTake_Stub(fakeSemaphoreTake);
  xQueueGenericSend_Stub(fakeSemaphoreGive);
  vQueueDelete_Stub(fakeQueueDelete);
  esp_timer_get_time_Stub(fakeTimerGetTime);

  esp_event_handler_register_Stub(fakeHandlerRegister);
  esp_event_post_Stub(fakeEventPost);

  esp_netif_get_handle_from_ifkey_Stub(fakeGetHandle);
  esp_netif_set_default_netif_Stub(fakeSetDefaultNetif);
  esp_netif_get_ip_info_Stub(fakeGetIpInfo);
  esp_netif_is_netif_up_Stub(fakeIsNetifUp);
}
