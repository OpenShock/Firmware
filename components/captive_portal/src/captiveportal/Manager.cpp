#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "captiveportal/Manager.h"

const char* const TAG = "CaptivePortal";

#include "AppHooks.h"
#include "BackendConfig.h"
#include "captiveportal/CaptivePortalConfig.h"
#include "captiveportal/CaptivePortalInstance.h"
#include "captiveportal/PortalPolicy.h"
#include "CommandHandler.h"
#include "FormatHelpers.h"
#include "GatewayConnectionManager.h"
#include "Logging.h"
#include "Temporal.h"
#include "wifi/WiFiConfig.h"

#include <esp_event.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <esp_wifi_default.h>

#include "SimpleMutex.h"
#include "util/Backoff.h"
#include "util/IPv4Utils.h"
#include "util/RetiredList.h"
#include "util/TaskUtils.h"

#include <atomic>
#include <cstring>
#include <memory>

using namespace OpenShock;

using CaptivePortalInstance = CaptivePortal::CaptivePortalInstance;
using PortalPolicy          = CaptivePortal::PortalPolicy;

// The manager task owns the portal's lifecycle and all of its state. Other tasks never touch that state: they send
// commands as task-notification bits, which also wake the task, and the 500 ms timer sends kCmdTick.
enum : uint32_t {
  kCmdTick             = 1 << 0,  // Also wakes the task after a change to s_forceClose
  kCmdAlwaysEnabledSet = 1 << 1,  // s_alwaysEnabled was changed; take over its value
  kCmdCloseWhenOnline  = 1 << 2,
};

static constexpr int64_t kStartupGracePeriodUs = CONFIG_OPENSHOCK_PORTAL_STARTUP_GRACE_MS * 1000LL;
static constexpr int64_t kAutoCloseDelayUs     = CONFIG_OPENSHOCK_PORTAL_AUTO_CLOSE_MS * 1000LL;

// Only ever touched by the manager task.
struct ManagerState {
  CaptivePortal::PortalPolicy policy {kAutoCloseDelayUs};
  bool alwaysEnabled        = false;
  bool alwaysEnabledUnsaved = false;  // Changed, and not in flash yet
  Backoff saveBackoff {1000, 60'000};
};

// The requested always-enabled setting, and what IsAlwaysEnabled() reports. Written by SetAlwaysEnabled().
static std::atomic<bool> s_alwaysEnabled = false;

static TaskHandle_t s_managerTask                        = nullptr;
static esp_timer_handle_t s_captivePortalUpdateLoopTimer = nullptr;

// OTA is flashing the static filesystem, so the portal has to stay closed
static SimpleMutex s_forceCloseMutex;
static CaptivePortal::ForceCloseState s_forceClose;           // Guarded by s_forceCloseMutex
static SemaphoreHandle_t s_forceCloseAcknowledged = nullptr;  // Wakes ForceClose() to look at s_forceClose again

// The running instance, read by any task that sends through it; only the manager task creates or retires it.
static SimpleMutex s_instanceMutex;
static std::shared_ptr<CaptivePortalInstance> s_instance = nullptr;
// Lock-free mirror of `s_instance != nullptr`, written under s_instanceMutex
static std::atomic<bool> s_instanceLive = false;
// Instances taken down whose destruction waits for other tasks to drop their references; destroyed by the manager task.
static RetiredList<CaptivePortalInstance> s_retiredInstances;
static esp_netif_t* s_apNetif = nullptr;
// Given once WIFI_EVENT_AP_START has added s_apNetif to lwIP, so its interface name can be read.
static SemaphoreHandle_t s_apStarted = nullptr;
// lwIP's name for s_apNetif, which the portal's servers bind to. Re-read on every start: lwIP only knows the netif
// while the AP runs, and gives it a new number each time the AP starts again.
static char s_apIfName[8]                   = {};
static constexpr TickType_t kApStartTimeout = pdMS_TO_TICKS(2000);

// A marker posted to the default event loop: once its handler runs, every event posted before it has been handled
ESP_EVENT_DEFINE_BASE(CAPTIVEPORTAL_PRIVATE_EVENTS);
enum {
  CAPTIVEPORTAL_PRIVATE_EVENT_LOOP_FLUSH,
};
static SemaphoreHandle_t s_loopFlushed = nullptr;
static std::atomic<uint32_t> s_loopFlushSeen {0};  // the latest marker the loop has handled
static uint32_t s_loopFlushPosted = 0;             // markers posted so far; manager task only

static_assert(IPv4Utils::IsSlash24Host(CONFIG_OPENSHOCK_PORTAL_AP_IP), "CONFIG_OPENSHOCK_PORTAL_AP_IP must be a dotted-decimal IPv4 address with a host octet of 1-254");

static void sendCommand(uint32_t command)
{
  if (s_managerTask != nullptr) {
    xTaskNotifyIndexed(s_managerTask, TaskUtils::kNotifyIndex, command, eSetBits);
  }
}

static bool isDeviceFullyConfigured()
{
  return Config::HasWiFiCredentials() && Config::HasBackendAuthToken();
}

static std::shared_ptr<CaptivePortalInstance> GetInstance()
{
  if (!s_instanceLive.load(std::memory_order_relaxed)) {
    return nullptr;
  }

  ScopedLock lock__(&s_instanceMutex);
  return s_instance;
}
std::shared_ptr<CaptivePortalInstance> CaptivePortal::GetLiveInstance(const CaptivePortalInstance* instance)
{
  auto live = GetInstance();
  return live.get() == instance ? live : nullptr;
}

static bool CreateInstance()
{
  auto instance = std::make_shared<CaptivePortalInstance>();
  if (!instance->ok()) {
    OS_LOGE(TAG, "Captive portal servers failed to start");
    return false;  // `instance` is destroyed here, nothing was published
  }

  ScopedLock lock__(&s_instanceMutex);
  s_instance = std::move(instance);
  s_instanceLive.store(true, std::memory_order_relaxed);
  return true;
}
// Unpublishes the instance and destroys it on this task. Other tasks may hold a copy for a moment while sending, so
// wait briefly for them to let go. Returns false if one still holds it; it is then destroyed on a later tick, still on
// this task, once released.
static bool DestroyInstance()
{
  {
    ScopedLock lock__(&s_instanceMutex);
    s_instanceLive.store(false, std::memory_order_relaxed);
    s_retiredInstances.retire(std::move(s_instance));  // Leaves s_instance null
  }

  for (int i = 0; i < 200; ++i) {  // up to ~2 s
    if (s_retiredInstances.reap()) {
      return true;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }

  OS_LOGW(TAG, "Captive portal instance still referenced elsewhere, destroying it once released");
  return false;
}

static CaptivePortal::ForceCloseState::Snapshot getForceClose()
{
  ScopedLock lock__(&s_forceCloseMutex);
  return s_forceClose.get();
}

// Registered after esp_wifi's default WIFI_EVENT_AP_START handler, so it runs once that one has added the AP netif
// to lwIP: only from then on does lwIP hand out the netif's real interface name.
static void captiveportal_onapstart(void*, esp_event_base_t, int32_t, void*)
{
  xSemaphoreGive(s_apStarted);
}

static void captiveportal_onloopflush(void*, esp_event_base_t, int32_t, void* data)
{
  s_loopFlushSeen.store(*static_cast<const uint32_t*>(data));
  xSemaphoreGive(s_loopFlushed);
}

// Waits until the default event loop has handled everything posted to it before this call
static bool waitForEventLoop(TickType_t timeout)
{
  // Each call posts its own marker and waits for that one: a marker left over from a call that timed out can still be
  // handled later, and must not pass for this call's.
  uint32_t marker = ++s_loopFlushPosted;
  xSemaphoreTake(s_loopFlushed, 0);
  if (esp_event_post(CAPTIVEPORTAL_PRIVATE_EVENTS, CAPTIVEPORTAL_PRIVATE_EVENT_LOOP_FLUSH, &marker, sizeof(marker), timeout) != ESP_OK) {
    return false;
  }

  TickType_t deadline = xTaskGetTickCount() + timeout;
  while (static_cast<int32_t>(s_loopFlushSeen.load() - marker) < 0) {
    TickType_t remaining = deadline - xTaskGetTickCount();
    if (static_cast<int32_t>(remaining) <= 0 || xSemaphoreTake(s_loopFlushed, remaining) != pdTRUE) {
      return false;
    }
  }
  return true;
}

static bool captiveportal_start()
{
  if (GetInstance() != nullptr) {
    OS_LOGD(TAG, "Already started");
    return true;
  }

  OS_LOGI(TAG, "Starting captive portal");

  // esp_wifi is already initialized by WiFiManager; create the AP netif once and
  // pin it to a fixed IP so the DNS/HTTP portal has a stable address.
  if (s_apNetif == nullptr) {
    s_apNetif = esp_netif_create_default_wifi_ap();
    if (s_apNetif == nullptr) {
      OS_LOGE(TAG, "Failed to create AP netif");
      return false;
    }

    esp_netif_ip_info_t ipInfo = {};
    esp_netif_str_to_ip4(CONFIG_OPENSHOCK_PORTAL_AP_IP, &ipInfo.ip);
    esp_netif_str_to_ip4(CONFIG_OPENSHOCK_PORTAL_AP_IP, &ipInfo.gw);
    esp_netif_str_to_ip4("255.255.255.0", &ipInfo.netmask);

    esp_netif_dhcps_stop(s_apNetif);
    esp_netif_set_ip_info(s_apNetif, &ipInfo);

    // DHCP option 114 (RFC 8910): points clients straight at the RFC 8908 captive-portal API, so modern Android/iOS
    // can open the portal without waiting for their connectivity probes to be redirected. esp_netif keeps the
    // pointer, so the string must outlive the netif.
    static char captivePortalUri[64];
    snprintf(captivePortalUri, sizeof(captivePortalUri), "http://%s/captive-portal/api", CONFIG_OPENSHOCK_PORTAL_AP_IP);  // RFC8908Handler's API path
    esp_err_t uriErr = esp_netif_dhcps_option(s_apNetif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, captivePortalUri, strlen(captivePortalUri));
    if (uriErr != ESP_OK) {
      OS_LOGW(TAG, "Failed to set DHCP captive portal URI: %s", esp_err_to_name(uriErr));
    }

    esp_netif_dhcps_start(s_apNetif);
  }

  // esp_netif_create_default_wifi_ap() registered esp_wifi's default handlers, so this one runs after them.
  static bool apStartHandlerRegistered = false;
  if (!apStartHandlerRegistered) {
    esp_err_t evtErr = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_START, captiveportal_onapstart, nullptr);
    if (evtErr == ESP_OK) {
      evtErr = esp_event_handler_register(CAPTIVEPORTAL_PRIVATE_EVENTS, CAPTIVEPORTAL_PRIVATE_EVENT_LOOP_FLUSH, captiveportal_onloopflush, nullptr);
    }
    if (evtErr != ESP_OK) {
      OS_LOGE(TAG, "Failed to register the AP start handlers: %s", esp_err_to_name(evtErr));
      return false;
    }
    apStartHandlerRegistered = true;
  }

  // AP SSID = prefix + this device's STA MAC (matches the old Arduino naming).
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);

  wifi_config_t apConfig = {};
  snprintf(reinterpret_cast<char*>(apConfig.ap.ssid), sizeof(apConfig.ap.ssid), "%s" BSSID_FMT, CONFIG_OPENSHOCK_FW_AP_PREFIX, BSSID_ARG(mac));
  apConfig.ap.ssid_len        = strlen(reinterpret_cast<char*>(apConfig.ap.ssid));
  apConfig.ap.channel         = 1;
  apConfig.ap.authmode        = WIFI_AUTH_OPEN;
  apConfig.ap.max_connection  = CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS;
  apConfig.ap.beacon_interval = 100;

  s_apIfName[0] = '\0';

  esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to enable AP mode: %s", esp_err_to_name(err));
    return false;
  }

  err = esp_wifi_set_config(WIFI_IF_AP, &apConfig);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to configure AP: %s", esp_err_to_name(err));
    esp_wifi_set_mode(WIFI_MODE_STA);
    return false;
  }

  // The servers bind to the AP's lwIP interface, which only exists once the AP has started. Reading its name earlier
  // returns another interface's (the STA's), and would put the portal on the LAN.
  //
  // Enabling the AP starts it with the config it had, and setting a different config (the first start after boot)
  // restarts it: stopped, its netif removed from lwIP, then started again under a new name. Both starts are queued on
  // the event loop by now. Reading the name between them gets nothing (the netif is gone) or the first start's (which
  // no longer exists), so let the loop handle them first, then take the start that stays.
  if (!waitForEventLoop(kApStartTimeout)) {
    OS_LOGW(TAG, "The event loop did not catch up with the AP start, the interface name may be stale");
  }
  if (!esp_netif_is_netif_up(s_apNetif)) {
    xSemaphoreTake(s_apStarted, 0);  // a start that has since been stopped again
    if (!esp_netif_is_netif_up(s_apNetif) && xSemaphoreTake(s_apStarted, kApStartTimeout) != pdTRUE) {
      OS_LOGE(TAG, "AP did not start");
      esp_wifi_set_mode(WIFI_MODE_STA);
      return false;
    }
  }

  err = esp_netif_get_netif_impl_name(s_apNetif, s_apIfName);
  if (err != ESP_OK) {
    s_apIfName[0] = '\0';
    OS_LOGE(TAG, "Failed to get the AP interface name: %s", esp_err_to_name(err));
    esp_wifi_set_mode(WIFI_MODE_STA);
    return false;  // the servers could not be bound to the AP, and must not listen on the LAN
  }

  // The waits above can take most of ForceClose()'s timeout: don't also bring the servers up only to stop them again
  if (getForceClose().active || !CreateInstance()) {
    esp_wifi_set_mode(WIFI_MODE_STA);
    return false;
  }

  return true;
}
static void captiveportal_stop()
{
  if (GetInstance() == nullptr) {
    OS_LOGD(TAG, "Already stopped");
    return;
  }

  OS_LOGI(TAG, "Stopping captive portal");

  DestroyInstance();

  // Drop the AP but keep the STA connection alive.
  esp_wifi_set_mode(WIFI_MODE_STA);
}

static void applyCommands(ManagerState& state, uint32_t commands)
{
  if ((commands & kCmdAlwaysEnabledSet) != 0) {
    state.alwaysEnabled        = s_alwaysEnabled.load(std::memory_order_relaxed);
    state.alwaysEnabledUnsaved = true;
    state.saveBackoff.reset();
    // Disabled from the backend: close once online rather than after the idle timeout
    state.policy.closeWhenOnline(!state.alwaysEnabled);
  }

  if ((commands & kCmdCloseWhenOnline) != 0) {
    state.policy.closeWhenOnline(true);
  }
}

// Persisted here rather than by the caller, which may be the websocket task; back-to-back changes coalesce into one
// write of the latest value. A failed write is retried, or the setting would silently revert at the next restart.
static void saveAlwaysEnabled(ManagerState& state)
{
  const int64_t now = OpenShock::millis();
  if (!state.alwaysEnabledUnsaved || !state.saveBackoff.ready(now)) {
    return;
  }
  if (Config::SetCaptivePortalConfig(Config::CaptivePortalConfig(state.alwaysEnabled))) {
    state.alwaysEnabledUnsaved = false;
    return;
  }
  OS_LOGE(TAG, "Failed to save captive portal config, trying again later");
  state.saveBackoff.backOff(now);
}

// Runs the captive-portal state machine once. This does heavy work (starting the portal constructs
// CaptivePortalInstance, which mounts LittleFS and spins up the HTTP/WS/DNS servers), so it runs on the dedicated
// manager task, never on the esp_timer task, whose 3.5KB stack would overflow.
static void captiveportal_tick(ManagerState& state)
{
  // Destroy instances an earlier stop had to leave behind once their last other holder lets go.
  bool allDestroyed = s_retiredInstances.reap();

  // ForceClose() returns only once the portal is fully torn down, so answer it before anything else.
  if (const auto forceClose = getForceClose(); forceClose.active) {
    if (GetInstance() != nullptr) {
      OS_LOGD(TAG, "Force-closing captive portal");
      captiveportal_stop();
      state.policy.closed();
      allDestroyed = s_retiredInstances.reap();
    }
    if (allDestroyed) {
      {
        ScopedLock lock__(&s_forceCloseMutex);
        s_forceClose.acknowledge(forceClose.request);  // Not a request made meanwhile: that has its own tick coming
      }
      xSemaphoreGive(s_forceCloseAcknowledged);
    }
    return;
  }

  PortalPolicy::Inputs in {
    .alwaysEnabled = state.alwaysEnabled,
    .rfOk          = CommandHandler::Ok(),
    .configured    = isDeviceFullyConfigured(),
    .connected     = GatewayConnectionManager::IsConnected(),
    .running       = false,
    .canOpen       = allDestroyed,  // A retired instance still holds the static filesystem and ports 80/53: a new one would fail to start and flap the AP on every tick
    .hasClients    = false,
    .now           = esp_timer_get_time(),
  };
  if (auto instance = GetInstance(); instance != nullptr) {
    // Only sample it: holding the reference across captiveportal_stop() would stall DestroyInstance()
    in.running    = true;
    in.hasClients = instance->hasClients();
    instance->retryDrain();
  }

  switch (state.policy.tick(in)) {
    case PortalPolicy::Action::None:
      break;
    case PortalPolicy::Action::Open:
      captiveportal_start();
      break;
    case PortalPolicy::Action::CloseDone:
      OS_LOGI(TAG, "Setup completed or portal disabled, closing captive portal");
      captiveportal_stop();
      break;
    case PortalPolicy::Action::CloseIdle:
      OS_LOGI(TAG, "Auto-closing captive portal AP (no clients for %d ms)", CONFIG_OPENSHOCK_PORTAL_AUTO_CLOSE_MS);
      captiveportal_stop();
      break;
  }
}

static void captiveportal_managertask(void* arg)
{
  ManagerState state = *static_cast<ManagerState*>(arg);
  delete static_cast<ManagerState*>(arg);

  for (;;) {
    uint32_t commands = 0;
    xTaskNotifyWaitIndexed(TaskUtils::kNotifyIndex, 0, UINT32_MAX, &commands, portMAX_DELAY);

    applyCommands(state, commands);
    saveAlwaysEnabled(state);
    captiveportal_tick(state);
  }
}

// esp_timer callback (runs on the esp_timer task, 3.5KB stack). Must stay trivial:
// it only kicks the manager task, which does the real work on its own stack.
static void captiveportal_timernotify(void*)
{
  sendCommand(kCmdTick);
}

bool CaptivePortal::Init()
{
  auto* initialState = new ManagerState();

  // Restore the persisted always-enabled setting before the hook can change it, so it survives a reboot.
  const bool alwaysEnabled    = Config::GetCaptivePortalConfig().alwaysEnabled;
  initialState->alwaysEnabled = alwaysEnabled;
  s_alwaysEnabled             = alwaysEnabled;

  // If device is already fully configured, set a startup grace period before opening portal
  if (isDeviceFullyConfigured()) {
    initialState->policy.startGrace(esp_timer_get_time() + kStartupGracePeriodUs);
    OS_LOGI(TAG, "Device fully configured, startup grace period of %d ms before opening portal", CONFIG_OPENSHOCK_PORTAL_STARTUP_GRACE_MS);
  }

  s_forceCloseAcknowledged = xSemaphoreCreateBinary();
  s_apStarted              = xSemaphoreCreateBinary();
  s_loopFlushed            = xSemaphoreCreateBinary();
  if (s_forceCloseAcknowledged == nullptr || s_apStarted == nullptr || s_loopFlushed == nullptr) {
    OS_LOGE(TAG, "Failed to create captive portal semaphores");
    delete initialState;
    return false;
  }

  if (TaskUtils::TaskCreateExpensive(captiveportal_managertask, "CaptivePortalManager", CONFIG_OPENSHOCK_PORTAL_MANAGER_TASK_STACK_SIZE, initialState, 1, &s_managerTask) != pdPASS) {
    OS_LOGE(TAG, "Failed to create captive portal manager task");
    delete initialState;
    return false;
  }

  AppHooks::RegisterCaptivePortal(CaptivePortal::BroadcastMessageBIN, CaptivePortal::SetAlwaysEnabled, CaptivePortal::IsRunning);

  esp_timer_create_args_t args = {
    .callback              = captiveportal_timernotify,
    .arg                   = nullptr,
    .dispatch_method       = ESP_TIMER_TASK,
    .name                  = "captive_portal_update",
    .skip_unhandled_events = true,
  };

  esp_err_t err;

  err = esp_timer_create(&args, &s_captivePortalUpdateLoopTimer);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to create captive portal update timer");
    return false;
  }

  err = esp_timer_start_periodic(s_captivePortalUpdateLoopTimer, 500'000);  // 500ms
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to start captive portal update timer");
    return false;
  }

  return true;
}

void CaptivePortal::SetUserDone()
{
  sendCommand(kCmdCloseWhenOnline);
}

void CaptivePortal::SetAlwaysEnabled(bool alwaysEnabled)
{
  s_alwaysEnabled = alwaysEnabled;
  if (s_managerTask == nullptr) {
    // No manager task to hand the write to yet
    Config::SetCaptivePortalConfig(Config::CaptivePortalConfig(alwaysEnabled));
    return;
  }
  sendCommand(kCmdAlwaysEnabledSet);  // The manager task saves it
}
bool CaptivePortal::IsAlwaysEnabled()
{
  return s_alwaysEnabled;
}

bool CaptivePortal::ForceClose(uint32_t timeoutMs)
{
  if (s_managerTask == nullptr) {
    return GetInstance() == nullptr;
  }

  uint32_t request;
  {
    ScopedLock lock__(&s_forceCloseMutex);
    request = s_forceClose.request();
  }
  sendCommand(kCmdTick);

  // The manager task stops the portal and answers once it is fully torn down (filesystem unmounted). It stays
  // force-closed even if this times out.
  const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeoutMs);
  while (true) {
    {
      ScopedLock lock__(&s_forceCloseMutex);
      if (s_forceClose.isAcknowledged(request)) {
        return true;
      }
    }
    // The semaphore may still be given from an earlier call that timed out, hence the loop
    const TickType_t remaining = deadline - xTaskGetTickCount();
    if (static_cast<int32_t>(remaining) <= 0 || xSemaphoreTake(s_forceCloseAcknowledged, remaining) != pdTRUE) {
      return false;
    }
  }
}

void CaptivePortal::ReleaseForceClose()
{
  {
    ScopedLock lock__(&s_forceCloseMutex);
    s_forceClose.release();
  }
  sendCommand(kCmdTick);
}

bool CaptivePortal::IsRunning()
{
  return s_instanceLive.load(std::memory_order_relaxed);
}

const char* CaptivePortal::ApIPv4String()
{
  return CONFIG_OPENSHOCK_PORTAL_AP_IP;
}

const char* CaptivePortal::ApInterfaceName()
{
  return s_apIfName;
}

bool CaptivePortal::SendMessageTXT(uint8_t socketId, std::string_view data)
{
  auto instance = GetInstance();
  if (instance == nullptr) return false;

  return instance->sendMessageTXT(socketId, data);
}
bool CaptivePortal::SendMessageBIN(uint8_t socketId, std::span<const uint8_t> data)
{
  auto instance = GetInstance();
  if (instance == nullptr) return false;

  return instance->sendMessageBIN(socketId, data);
}

bool CaptivePortal::BroadcastMessageTXT(std::string_view data)
{
  auto instance = GetInstance();
  if (instance == nullptr) return false;

  return instance->broadcastMessageTXT(data);
}
bool CaptivePortal::BroadcastMessageBIN(std::span<const uint8_t> data)
{
  auto instance = GetInstance();
  if (instance == nullptr) return false;

  return instance->broadcastMessageBIN(data);
}
