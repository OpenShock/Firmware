// The backend config changing while GatewayConnectionManager is waiting for the backend: the real manager, JsonAPI and
// config store against a scripted backend, which can change the config in the middle of a request. A token may only ever
// be sent to its own domain, and an answer about a config that is gone may not touch the one that replaced it.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "config_test_helpers.h"
#include "faults.h"

#include "events/Events.h"
#include "GatewayClient.h"
#include "GatewayConnectionManager.h"
#include "http/HTTPRequestManager.h"
#include "serialization/WSLocal.h"
#include "wifi/WiFiManager.h"

#include <esp_timer.h>

#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace OpenShock;
using namespace ConfigTest;

namespace {
  const Config::BackendConfig kOld("old.example.org", "old-token");
  const Config::BackendConfig kNew("new.example.org", "new-token");
  // The gateway each backend assigns
  const std::string kOldGateway = "gw.old.example.org";
  const std::string kNewGateway = "gw.new.example.org";

  constexpr const char* kLinkPath = "/1/device/pair/";
  constexpr const char* kInfoPath = "/1/device/self";
  constexpr const char* kLcgPath  = "/2/device/assignLCG";

  int64_t s_nowMs = 0;
  bool s_hasIp    = false;
  std::vector<std::string> s_requests;     // "<domain><path>"
  std::vector<std::string> s_connections;  // "<gateway> <token>"
  std::map<const GatewayClient*, std::string> s_clientTokens;
  int s_status = 200;                      // what the backend answers
  std::function<void()> s_whileInFlight;   // runs once, while the next request is waiting for its answer

  void Tick()
  {
    GatewayConnectionManager::Update();
  }

  // A hub that has just got online with `backend` configured. The manager's state is static, so the previous test's
  // connection and backoffs are run out first.
  void Boot(const Config::BackendConfig& backend)
  {
    s_whileInFlight = nullptr;
    s_status        = 200;
    s_hasIp         = false;
    Tick();
    Tick();
    GatewayConnectionManager::UnLink();
    s_nowMs += 24 * 60 * 60 * 1000;

    Full config;
    config.backend = backend;
    InitWith(config);
    s_hasIp = true;
    s_requests.clear();
    s_connections.clear();
  }

  // Runs the main task until a gateway is connected: `backend`'s, with nothing else asked or connected on the way
  void AssertConnects(const Config::BackendConfig& backend, const std::string& gateway)
  {
    s_requests.clear();
    s_connections.clear();
    for (int i = 0; i < 3 && s_connections.empty(); ++i) {
      Tick();
    }
    TEST_ASSERT_EQUAL_size_t(2, s_requests.size());
    TEST_ASSERT_EQUAL_STRING((backend.domain + kInfoPath).c_str(), s_requests[0].c_str());
    TEST_ASSERT_EQUAL_STRING((backend.domain + kLcgPath + "?version=2").c_str(), s_requests[1].c_str());
    TEST_ASSERT_EQUAL_size_t(1, s_connections.size());
    TEST_ASSERT_EQUAL_STRING((gateway + " " + backend.authToken).c_str(), s_connections[0].c_str());
    TEST_ASSERT_TRUE(GatewayConnectionManager::IsConnected());
  }

  // Both what the hub runs on and what is stored
  void AssertBackend(const char* domain, const char* token)
  {
    for (int reloaded = 0; reloaded < 2; ++reloaded) {
      TEST_ASSERT_EQUAL_STRING(domain, Config::GetBackendDomain().c_str());
      TEST_ASSERT_EQUAL_STRING(token, Config::GetBackendAuthToken().c_str());
      Reload();
    }
  }

  void ChangeToNew()
  {
    TEST_ASSERT_TRUE(Config::SetBackendConfig(kNew));
  }
  void ChangeDomainOnly()
  {
    TEST_ASSERT_TRUE(Config::SetBackendDomain(kNew.domain));
  }
}  // namespace

// ---------------------------------------------------------------------------
// What the manager runs on
// ---------------------------------------------------------------------------

ESP_EVENT_DEFINE_BASE(OPENSHOCK_EVENTS);

extern "C" int64_t esp_timer_get_time(void)
{
  return s_nowMs * 1000;
}

bool WiFiManager::IsConnected()
{
  return s_hasIp;
}
bool WiFiManager::GetIPAddress(char* ipAddress)
{
  if (s_hasIp) {
    strcpy(ipAddress, "192.0.2.1");
  }
  return s_hasIp;
}

bool Serialization::Local::SerializeAccountLinkStatusEvent(bool, Common::SerializationCallbackFn)
{
  return true;
}

HTTP::Client::Client() noexcept = default;
HTTP::Client::~Client()         = default;

HTTP::Response<std::string> HTTP::Client::GetString(std::string_view url, const std::map<std::string, std::string>& headers, std::span<const uint16_t>, uint32_t)
{
  const std::string request = std::string(url).substr(strlen("https://"));
  const std::string domain  = request.substr(0, request.find('/'));
  const std::string path    = request.substr(domain.size());
  s_requests.push_back(request);

  if (auto token = headers.find("DeviceToken"); token != headers.end()) {
    TEST_ASSERT_EQUAL_STRING_MESSAGE((domain == kOld.domain ? kOld : kNew).authToken.c_str(), token->second.c_str(), "token sent to another domain");
  }

  if (auto change = std::exchange(s_whileInFlight, nullptr)) {
    change();
  }

  if (s_status != 200) {
    return {RequestResult::CodeRejected, s_status, {}};
  }
  if (path.starts_with(kLinkPath)) {
    return {RequestResult::Success, 200, R"({"data":"linked-token"})"};
  }
  if (path == kInfoPath) {
    return {RequestResult::Success, 200, R"({"data":{"id":"hub","name":"Hub","shockers":[]}})"};
  }
  TEST_ASSERT_TRUE(path.starts_with(kLcgPath));
  return {RequestResult::Success, 200, R"({"host":"gw.)" + domain + R"(","port":443,"path":"/ws","country":"XX"})"};
}

GatewayClient::GatewayClient(const std::string& authToken)
  : m_client(nullptr)
  , m_wsTask(nullptr)
  , m_state(GatewayClientState::Disconnected)
  , m_retired(false)
{
  s_clientTokens[this] = authToken;
}
GatewayClient::~GatewayClient()
{
  s_clientTokens.erase(this);
}
void GatewayClient::connect(const std::string& host, uint16_t, const std::string&)
{
  if (m_retired) {
    return;
  }
  s_connections.push_back(host + " " + s_clientTokens[this]);
  m_state = GatewayClientState::Connected;
}
bool GatewayClient::loop()
{
  return m_state != GatewayClientState::Disconnected;
}
void GatewayClient::retire()
{
  m_retired = true;
  m_state   = GatewayClientState::Disconnected;
}
bool GatewayClient::sendMessageTXT(std::string_view)
{
  return false;
}
bool GatewayClient::sendMessageBIN(std::span<const uint8_t>)
{
  return false;
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

TEST_CASE("A linked hub connects, and linking stores the token", "[config][gateway]")
{
  Boot(kOld);
  AssertConnects(kOld, kOldGateway);

  Boot({kOld.domain, ""});
  TEST_ASSERT_FALSE(GatewayConnectionManager::IsLinked());
  Tick();  // Online
  TEST_ASSERT_TRUE(GatewayConnectionManager::Link("123456") == AccountLinkResultCode::Success);
  TEST_ASSERT_EQUAL_STRING("old.example.org/1/device/pair/123456", s_requests.at(0).c_str());
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsLinked());
  AssertBackend("old.example.org", "linked-token");
}

TEST_CASE("Unlink keeps the session until the token can be cleared", "[config][gateway]")
{
  Boot(kOld);
  AssertConnects(kOld, kOldGateway);
  Faults::nvsSet = {.where = "token", .count = 1};
  TEST_ASSERT_FALSE(GatewayConnectionManager::UnLink());
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsLinked());
  AssertBackend("old.example.org", "old-token");

  TEST_ASSERT_TRUE(GatewayConnectionManager::UnLink());
  TEST_ASSERT_FALSE(GatewayConnectionManager::IsLinked());
  AssertBackend("old.example.org", "");
}

TEST_CASE("A link answered after the backend changed stores nothing", "[config][gateway]")
{
  Boot({kOld.domain, ""});
  Tick();  // Online
  s_whileInFlight = ChangeDomainOnly;
  TEST_ASSERT_TRUE(GatewayConnectionManager::Link("123456") == AccountLinkResultCode::ConfigSaveFailed);
  TEST_ASSERT_FALSE(GatewayConnectionManager::IsLinked());
  AssertBackend("new.example.org", "");

  Boot(kOld);
  Tick();
  s_whileInFlight = ChangeToNew;
  TEST_ASSERT_TRUE(GatewayConnectionManager::Link("123456") == AccountLinkResultCode::ConfigSaveFailed);
  AssertBackend("new.example.org", "new-token");

  Boot(kOld);
  Tick();
  s_whileInFlight = GatewayConnectionManager::UnLink;
  TEST_ASSERT_TRUE(GatewayConnectionManager::Link("123456") == AccountLinkResultCode::ConfigSaveFailed);
  TEST_ASSERT_FALSE(GatewayConnectionManager::IsLinked());
  AssertBackend("old.example.org", "");
}

TEST_CASE("A token checked with a backend that changed is not stored", "[config][gateway]")
{
  Boot(kOld);
  ChangeDomainOnly();
  TEST_ASSERT_TRUE(GatewayConnectionManager::SetAuthToken(kOld, "checked-token") == Config::BackendTokenUpdate::Superseded);
  AssertBackend("new.example.org", "");

  TEST_ASSERT_TRUE(GatewayConnectionManager::SetAuthToken(Config::GetBackendConfig(), "new-token") == Config::BackendTokenUpdate::Saved);
  AssertConnects(kNew, kNewGateway);
}

TEST_CASE("The answer to a token check does not outlive the backend it was for", "[config][gateway]")
{
  for (int status : {200, 401, 500}) {
    Boot(kOld);
    s_status        = status;
    s_whileInFlight = ChangeToNew;
    Tick();
    TEST_ASSERT_EQUAL_size_t(1, s_requests.size());
    TEST_ASSERT_FALSE(GatewayConnectionManager::IsLinked());
    AssertBackend("new.example.org", "new-token");

    // Neither the 401 nor the failure holds the new token back
    s_status = 200;
    AssertConnects(kNew, kNewGateway);
  }
}

TEST_CASE("The answer to a gateway lookup does not outlive the backend it was for", "[config][gateway]")
{
  for (int status : {200, 401, 500}) {
    Boot(kOld);
    Tick();  // Verifies the token and creates the client
    TEST_ASSERT_TRUE(GatewayConnectionManager::IsLinked());

    s_status        = status;
    s_whileInFlight = ChangeToNew;
    Tick();
    TEST_ASSERT_EQUAL_size_t(2, s_requests.size());
    TEST_ASSERT_EQUAL_size_t(0, s_connections.size());
    AssertBackend("new.example.org", "new-token");

    s_status = 200;
    s_nowMs += CONFIG_OPENSHOCK_GATEWAY_CONNECT_RETRY_MS;  // Shorter than the hold-off after a 401
    AssertConnects(kNew, kNewGateway);
  }
}

TEST_CASE("A backend change drops the session of the old one", "[config][gateway]")
{
  Boot(kOld);
  AssertConnects(kOld, kOldGateway);
  ChangeDomainOnly();
  s_requests.clear();
  Tick();
  Tick();
  TEST_ASSERT_FALSE(GatewayConnectionManager::IsConnected());
  TEST_ASSERT_EQUAL_size_t(0, s_requests.size());

  // Between creating the client and looking up its gateway
  Boot(kOld);
  Tick();
  ChangeToNew();
  AssertConnects(kNew, kNewGateway);
}

TEST_CASE("A 401 for the current token still holds off the next check and keeps the token", "[config][gateway]")
{
  Boot(kOld);
  s_status = 401;
  Tick();
  Tick();
  TEST_ASSERT_EQUAL_size_t(1, s_requests.size());
  AssertBackend("old.example.org", "old-token");
}
