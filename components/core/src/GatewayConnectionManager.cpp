#include <freertos/FreeRTOS.h>

#include "GatewayConnectionManager.h"

const char* const TAG = "GatewayConnectionManager";

#include "visual/VisualStateManager.h"

#include "AppHooks.h"
#include "BackendConfig.h"
#include "events/Events.h"
#include "GatewayClient.h"
#include "http/JsonAPI.h"
#include "LinkCode.h"
#include "Logging.h"
#include "serialization/WSLocal.h"
#include "Temporal.h"

#include "SimpleMutex.h"
#include "util/Backoff.h"
#include "util/RetiredList.h"
#include "wifi/WiFiManager.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

const char* const AUTH_TOKEN_FILE = "/authToken";

const uint8_t FLAG_NONE   = 0;
const uint8_t FLAG_HAS_IP = 1 << 0;
const uint8_t FLAG_LINKED = 1 << 1;

const uint8_t LINK_CODE_LENGTH = 6;

static std::atomic<uint8_t> s_flags = 0;

// Retry timing, owned by the main task (Update()). Other tasks ask for a reset through s_retryResetRequested.
// After the backend rejects the token
static OpenShock::Backoff s_authBackoff(CONFIG_OPENSHOCK_GATEWAY_AUTH_RETRY_MS, CONFIG_OPENSHOCK_GATEWAY_AUTH_RETRY_MS);
// Between LCG connection attempts
static OpenShock::Backoff s_connectBackoff(CONFIG_OPENSHOCK_GATEWAY_CONNECT_RETRY_MS, CONFIG_OPENSHOCK_GATEWAY_CONNECT_RETRY_MS);
// After a failed hub info fetch: doubling from the first value up to the cap
static OpenShock::Backoff s_hubInfoBackoff(CONFIG_OPENSHOCK_GATEWAY_HUB_INFO_RETRY_MIN_MS, CONFIG_OPENSHOCK_GATEWAY_HUB_INFO_RETRY_MAX_MS);
static std::atomic<bool> s_retryResetRequested = false;
static OpenShock::SimpleMutex s_clientMutex;
static std::shared_ptr<OpenShock::GatewayClient> s_wsClient = nullptr;
// Clients taken out of service but not yet destroyed. Destruction blocks (websocket close + task stop), so it is
// deferred to the main task (Update()) instead of running under s_clientMutex, on the event loop, or on the websocket
// task (where stopping the client from inside its own task is not allowed).
static OpenShock::RetiredList<OpenShock::GatewayClient> s_retiredClients;

// Bumped under s_clientMutex whenever the client is torn down (token change, unlink, WiFi loss). A token verification
// that started under an older generation is stale and must not create a client or mark the hub linked.
static uint32_t s_clientGeneration = 0;

// The domain and token s_wsClient was created with, and the only ones it may be used with. Main task only.
static OpenShock::Config::BackendConfig s_clientBackend;

static std::shared_ptr<OpenShock::GatewayClient> GetClient()
{
  OpenShock::ScopedLock lock__(&s_clientMutex);
  return s_wsClient;
}
static uint32_t GetClientGeneration()
{
  OpenShock::ScopedLock lock__(&s_clientMutex);
  return s_clientGeneration;
}
static void DestroyClient()
{
  std::shared_ptr<OpenShock::GatewayClient> client;
  {
    OpenShock::ScopedLock lock__(&s_clientMutex);
    ++s_clientGeneration;
    client = std::move(s_wsClient);  // Leaves s_wsClient null
  }
  if (client != nullptr) {
    client->retire();  // Outside s_clientMutex: it posts an event
    s_retiredClients.retire(std::move(client));
  }
}

// The backend answered 401 to the token in use as of `generation`: it was revoked, or the hub was deleted. Drops the
// session and shows the hub as unlinked. The token stays stored and is checked again after the auth backoff, since a
// rejection can also be the backend's mistake. Nothing happens if the client was torn down meanwhile (a new token,
// unlinked, WiFi lost): the answer is about a session that is gone.
static void HandleTokenRejected(uint32_t generation)
{
  std::shared_ptr<OpenShock::GatewayClient> client;
  uint8_t previousFlags;
  {
    OpenShock::ScopedLock lock__(&s_clientMutex);
    if (s_clientGeneration != generation) {
      return;
    }
    ++s_clientGeneration;
    client        = std::move(s_wsClient);  // Leaves s_wsClient null
    previousFlags = s_flags.fetch_and(static_cast<uint8_t>(~FLAG_LINKED), std::memory_order_relaxed);
  }

  if (client != nullptr) {
    client->retire();  // Outside s_clientMutex: it posts an event
    s_retiredClients.retire(std::move(client));
  }

  if ((previousFlags & FLAG_LINKED) != 0) {
    OpenShock::Serialization::Local::SerializeAccountLinkStatusEvent(false, OpenShock::AppHooks::CaptivePortalBroadcastMessageBIN);
  }
}

static void handleWiFiStateChanged(void* arg, esp_event_base_t base, int32_t id, void* data)
{
  (void)arg;
  (void)base;
  (void)id;

  switch (*static_cast<OpenShockWiFiState*>(data)) {
    case OPENSHOCK_WIFI_STATE_GOT_IP:
      s_flags.fetch_or(FLAG_HAS_IP, std::memory_order_relaxed);
      OS_LOGD(TAG, "Got IP address");
      break;
    case OPENSHOCK_WIFI_STATE_DISCONNECTED:
      // Linked is about the token, not the connection; keep it so the UI doesn't show the hub unlinked on WiFi loss
      s_flags.fetch_and(static_cast<uint8_t>(~FLAG_HAS_IP), std::memory_order_relaxed);
      DestroyClient();
      OS_LOGD(TAG, "Lost IP address");
      break;
    default:
      break;
  }
}

using namespace OpenShock;
namespace JsonAPI = OpenShock::Serialization::JsonAPI;

bool GatewayConnectionManager::Init()
{
  esp_err_t err = esp_event_handler_register(OPENSHOCK_EVENTS, OPENSHOCK_EVENT_WIFI_STATE_CHANGED, handleWiFiStateChanged, nullptr);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register WiFi state event handler: %s", esp_err_to_name(err));
    return false;
  }

  return true;
}

bool GatewayConnectionManager::IsConnected()
{
  auto client = GetClient();
  if (client == nullptr) {
    return false;
  }

  return client->state() == GatewayClientState::Connected;
}

bool GatewayConnectionManager::IsLinked()
{
  return (s_flags.load(std::memory_order_relaxed) & FLAG_LINKED) != 0;
}

AccountLinkResultCode GatewayConnectionManager::Link(std::string_view linkCode)
{
  if ((s_flags.load(std::memory_order_relaxed) & FLAG_HAS_IP) == 0) {
    return AccountLinkResultCode::NoInternetConnection;
  }

  OS_LOGD(TAG, "Attempting to link to account");

  if (linkCode.length() != LINK_CODE_LENGTH) {
    OS_LOGE(TAG, "Invalid link code length: expected %zu, got %zu", static_cast<size_t>(LINK_CODE_LENGTH), linkCode.length());
    return AccountLinkResultCode::InvalidCodeLength;
  }
  // The code becomes part of the request path, so anything else in it could change which endpoint is called
  if (!LinkCode::HasValidCharacters(linkCode)) {
    OS_LOGE(TAG, "Invalid link code: only letters and digits are allowed");
    return AccountLinkResultCode::InvalidCode;
  }

  // The token that comes back is for this domain, and replaces this token
  const Config::BackendConfig backend = Config::GetBackendConfig();

  auto response = HTTP::JsonAPI::LinkAccount(backend.domain, linkCode);

  if (response.code == 404) {
    OS_LOGW(TAG, "Account link failed: backend rejected the link code as invalid (404)");
    return AccountLinkResultCode::InvalidCode;
  }

  if (response.result != HTTP::RequestResult::Success) {
    OS_LOGE(TAG, "Account link request failed: %s (result=%hhu, http=%d)", response.ResultToString(), std::to_underlying(response.result), response.code);

    switch (response.result) {
      case HTTP::RequestResult::RateLimited:
        return AccountLinkResultCode::RateLimited;
      case HTTP::RequestResult::TimedOut:
        return AccountLinkResultCode::RequestTimedOut;
      case HTTP::RequestResult::InvalidURL:
      case HTTP::RequestResult::RequestFailed:
        return AccountLinkResultCode::RequestFailed;
      case HTTP::RequestResult::CodeRejected:
        return AccountLinkResultCode::ServerError;
      case HTTP::RequestResult::ParseFailed:
        return AccountLinkResultCode::InvalidResponse;
      default:  // InternalError (e.g. no backend domain configured, URI truncated), Cancelled, ...
        return AccountLinkResultCode::InternalError;
    }
  }

  if (response.code != 200) {
    OS_LOGE(TAG, "Account link failed: unexpected response code %d from backend", response.code);
    return AccountLinkResultCode::ServerError;
  }

  if (response.data.authToken.empty()) {
    OS_LOGE(TAG, "Account link failed: backend returned an empty auth token");
    return AccountLinkResultCode::InvalidResponse;
  }

  switch (Config::CompareExchangeBackendAuthToken(backend, std::move(response.data.authToken))) {
    case Config::BackendTokenUpdate::Saved:
      break;
    case Config::BackendTokenUpdate::Superseded:
      OS_LOGW(TAG, "Account link failed: the backend domain or auth token changed meanwhile, discarding the new token");
      return AccountLinkResultCode::ConfigSaveFailed;
    case Config::BackendTokenUpdate::SaveFailed:
      OS_LOGE(TAG, "Account link failed: could not persist auth token to flash");
      return AccountLinkResultCode::ConfigSaveFailed;
  }

  // Only drop the existing connection once the new token is in place; a failed link keeps the current session.
  s_retryResetRequested = true;  // A new token deserves an immediate check, whatever the old one's backoff
  DestroyClient();

  s_flags.fetch_or(FLAG_LINKED, std::memory_order_relaxed);
  OS_LOGD(TAG, "Successfully linked to account");

  return AccountLinkResultCode::Success;
}
bool GatewayConnectionManager::UnLink()
{
  // Token first: a verification still in flight then either sees it gone or is invalidated by DestroyClient. The flag
  // last: a verification that passed its generation check before DestroyClient may already have set it.
  if (!Config::ClearBackendAuthToken()) {
    // The token stays in use: dropping the connection would only have the hub link itself again
    OS_LOGE(TAG, "Failed to clear the auth token, staying linked");
    return false;
  }
  DestroyClient();
  s_flags.fetch_and(static_cast<uint8_t>(~FLAG_LINKED), std::memory_order_relaxed);

  return true;
}
Config::BackendTokenUpdate GatewayConnectionManager::SetAuthToken(const Config::BackendConfig& expected, std::string authToken)
{
  const Config::BackendTokenUpdate result = Config::CompareExchangeBackendAuthToken(expected, std::move(authToken));
  if (result != Config::BackendTokenUpdate::Saved) {
    return result;
  }

  // Drop the session using the old token; the main task verifies the new one and reconnects (and broadcasts the link status).
  s_flags.fetch_and(static_cast<uint8_t>(~FLAG_LINKED), std::memory_order_relaxed);
  s_retryResetRequested = true;  // A new token deserves an immediate check
  DestroyClient();

  return result;
}

bool GatewayConnectionManager::SendMessageTXT(std::string_view data)
{
  auto client = GetClient();
  if (client == nullptr) {
    return false;
  }

  return client->sendMessageTXT(data);
}

bool GatewayConnectionManager::SendMessageBIN(std::span<const uint8_t> data)
{
  auto client = GetClient();
  if (client == nullptr) {
    return false;
  }

  return client->sendMessageBIN(data);
}

static bool FetchHubInfo(const Config::BackendConfig& backend, uint32_t generation)
{
  // TODO: this function is very slow, should be optimized!
  if ((s_flags.load(std::memory_order_relaxed) & FLAG_HAS_IP) == 0) {
    return false;
  }

  if (!s_authBackoff.ready(OpenShock::millis())) {
    return false;
  }

  auto response = HTTP::JsonAPI::GetHubInfo(backend);

  if (!Config::IsCurrentBackendConfig(backend)) {
    OS_LOGD(TAG, "Backend config changed while verifying the auth token, discarding result");
    return false;  // Whatever the answer, a 401 included, it says nothing about the current token
  }

  if (response.code == 401) {
    OS_LOGW(TAG, "The backend rejected the auth token, checking it again in %d s", CONFIG_OPENSHOCK_GATEWAY_AUTH_RETRY_MS / 1000);
    s_authBackoff.backOff(OpenShock::millis());
    HandleTokenRejected(generation);  // Still marked linked when the token was revoked while the WiFi was down
    return false;
  }

  if (response.result == HTTP::RequestResult::RateLimited) {
    return false;  // Just return false, don't spam the console with errors
  }
  if (response.result != HTTP::RequestResult::Success) {
    OS_LOGE(TAG, "Error while fetching hub info: %s %d", response.ResultToString(), response.code);
    return false;
  }

  if (response.code != 200) {
    OS_LOGE(TAG, "Unexpected response code: %d", response.code);
    return false;
  }

  OS_LOGI(TAG, "Hub ID:   %s", response.data.hubId.c_str());
  OS_LOGI(TAG, "Hub Name: %s", response.data.hubName.c_str());
  OS_LOGI(TAG, "Shockers:");
  for (auto& shocker : response.data.shockers) {
    OS_LOGI(TAG, "  [%s] rf=%u model=%u", shocker.id.c_str(), shocker.rfId, std::to_underlying(shocker.model));
  }

  return true;
}

static bool StartConnectingToLCG()
{
  const uint32_t generation = GetClientGeneration();  // Before the client: only this task creates one, so they belong together

  auto client = GetClient();
  if (client == nullptr) {
    OS_LOGD(TAG, "wsClient is null");
    return false;
  }

  if (client->state() != GatewayClientState::Disconnected) {
    return false;
  }

  int64_t msNow = OpenShock::millis();
  if (!s_authBackoff.ready(msNow) || !s_connectBackoff.ready(msNow)) {
    return false;
  }
  s_connectBackoff.backOff(msNow);

  auto response = HTTP::JsonAPI::AssignLcg(s_clientBackend);

  if (!Config::IsCurrentBackendConfig(s_clientBackend)) {
    OS_LOGD(TAG, "Backend config changed while fetching the LCG endpoint, discarding result");
    return false;  // Update() replaces the client
  }

  if (response.code == 401) {
    OS_LOGW(TAG, "The backend rejected the auth token, checking it again in %d s", CONFIG_OPENSHOCK_GATEWAY_AUTH_RETRY_MS / 1000);
    s_authBackoff.backOff(OpenShock::millis());
    HandleTokenRejected(generation);
    return false;
  }

  if (response.result == HTTP::RequestResult::RateLimited) {
    return false;  // Just return false, don't spam the console with errors
  }
  if (response.result != HTTP::RequestResult::Success) {
    OS_LOGE(TAG, "Error while fetching LCG endpoint: %s %d", response.ResultToString(), response.code);
    return false;
  }

  if (response.code != 200) {
    OS_LOGE(TAG, "Unexpected response code: %d", response.code);
    return false;
  }

  OS_LOGI(TAG, "Connecting to LCG endpoint { host: '%s', port: %hu, path: '%s' } in country %s", response.data.host.c_str(), response.data.port, response.data.path.c_str(), response.data.country.c_str());
  client->connect(response.data.host, response.data.port, response.data.path);

  return true;
}

static void InitializeClient()
{
  DestroyClient();
  uint32_t generation = GetClientGeneration();

  // No client; check prerequisites
  if ((s_flags.load(std::memory_order_relaxed) & FLAG_HAS_IP) == 0 || !Config::HasBackendAuthToken()) {
    return;
  }

  int64_t now = OpenShock::millis();
  if (!s_authBackoff.ready(now) || !s_hubInfoBackoff.ready(now)) {
    return;  // Checked here so an auth hold-off doesn't also count as a hub info failure and stack the two backoffs
  }

  const Config::BackendConfig backend = Config::GetBackendConfig();
  if (backend.authToken.empty()) {
    return;  // Cleared since the check above
  }
  if (!FetchHubInfo(backend, generation)) {
    // Back off on failure so an unreachable backend isn't polled on every update tick. Not for a config that was
    // replaced meanwhile: the new one hasn't failed.
    if (Config::IsCurrentBackendConfig(backend)) {
      s_hubInfoBackoff.backOff(OpenShock::millis());
    }
    return;
  }
  s_hubInfoBackoff.reset();

  {
    // The token may have been cleared or replaced (UnLink / Link / SetAuthToken) while the request was in flight.
    // Those tear the client down, bumping the generation, so checking it under the same lock as creating the client
    // leaves no window for them. A domain change or config import only shows in the config; one that comes after this
    // check is caught by Update().
    ScopedLock lock__(&s_clientMutex);
    if (s_clientGeneration != generation || !Config::IsCurrentBackendConfig(backend)) {
      OS_LOGD(TAG, "Auth token changed while verifying it, discarding result");
      return;
    }

    s_flags.fetch_or(FLAG_LINKED, std::memory_order_relaxed);
    s_wsClient      = std::make_shared<OpenShock::GatewayClient>(backend.authToken);
    s_clientBackend = backend;
  }
  OS_LOGD(TAG, "Successfully verified auth token");

  Serialization::Local::SerializeAccountLinkStatusEvent(true, AppHooks::CaptivePortalBroadcastMessageBIN);
}

// The WiFi state events are edges posted to the default loop with a short timeout, so one can be dropped when its
// queue is full. Reconcile with the actual WiFi state every tick so a lost edge can't strand the connection.
static void reconcileConnectivity()
{
  bool hasIp = (s_flags.load(std::memory_order_relaxed) & FLAG_HAS_IP) != 0;
  if (hasIp && !WiFiManager::IsConnected()) {
    OS_LOGW(TAG, "Missed a WiFi disconnect, dropping the gateway connection");
    s_flags.fetch_and(static_cast<uint8_t>(~FLAG_HAS_IP), std::memory_order_relaxed);
    DestroyClient();
  } else if (!hasIp) {
    char ip[16];
    if (WiFiManager::GetIPAddress(ip) && strcmp(ip, "0.0.0.0") != 0) {
      OS_LOGW(TAG, "Missed a got-IP event, recovering");
      s_flags.fetch_or(FLAG_HAS_IP, std::memory_order_relaxed);
    }
  }
}

void GatewayConnectionManager::Update()
{
  s_retiredClients.reap();
  reconcileConnectivity();

  if (s_retryResetRequested.exchange(false)) {
    s_authBackoff.reset();
    s_hubInfoBackoff.reset();
  }

  auto client = GetClient();
  if (client != nullptr && !Config::IsCurrentBackendConfig(s_clientBackend)) {
    OS_LOGI(TAG, "Backend config changed, dropping the gateway connection");
    client = nullptr;  // InitializeClient() below retires it and starts over with the current config
    s_authBackoff.reset();
    s_hubInfoBackoff.reset();
  }
  if (client != nullptr) {
    // Client exists; run its loop and optionally reconnect
    if (client->loop()) {
      return;
    }

    StartConnectingToLCG();
    return;
  }

  // Only ever called from the main task, so initialization can't race with itself.
  InitializeClient();
}
