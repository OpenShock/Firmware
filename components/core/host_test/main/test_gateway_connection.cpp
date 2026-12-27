// GatewayConnectionManager: linked state, token rejection and reconnects.
#include "host_fakes.h"

#include "unity.h"

#include "GatewayConnectionManager.h"
#include "wifi/WiFiManager.h"

using namespace HostFake;
using namespace OpenShock;
using Payload = Serialization::Local::HubToLocalMessagePayload;

// The main loop for a while
static void RunMain(int seconds)
{
  for (int i = 0; i < seconds; ++i) {
    GatewayConnectionManager::Update();
    RunEvents();
    Now += 1000;
  }
}

static void ConnectEthernet()
{
  EthernetLink(true);
  RunEvents();
  EthernetLease(1);
  RunEvents();
}

static void AssertLastLinkStatus(bool linked)
{
  TEST_ASSERT_FALSE(Portal.empty());
  const auto* event = Portal.back().get()->payload_as_AccountLinkStatusEvent();
  TEST_ASSERT_NOT_NULL(event);
  TEST_ASSERT_EQUAL(linked, event->linked());
}

TEST_CASE("a token rejected at boot leaves the hub unlinked", "[gateway]")
{
  Reset();
  AuthToken   = "revoked";
  HubInfoCode = 401;
  ConnectEthernet();

  RunMain(60);

  TEST_ASSERT_FALSE(GatewayConnectionManager::IsLinked());
  TEST_ASSERT_EQUAL(1, HubInfos.size());  // Held off, not repeated every tick
  TEST_ASSERT_EQUAL(0, CountPortal(Payload::AccountLinkStatusEvent));
}

TEST_CASE("a token revoked while linked is reported once, and works again if restored", "[gateway]")
{
  Reset();
  AuthToken = "token";
  ConnectEthernet();
  RunMain(25);  // Past the longest reconnect delay an earlier test can have left
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsLinked());
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsConnected());
  Portal.clear();

  // The connection drops, and by the time it is back the backend no longer knows the token
  HubInfoCode = 401;
  EthernetLink(false);
  RunEvents();
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsLinked());  // No network says nothing about the token
  ConnectEthernet();
  RunMain(60);

  TEST_ASSERT_FALSE(GatewayConnectionManager::IsLinked());
  TEST_ASSERT_FALSE(GatewayConnectionManager::IsConnected());
  TEST_ASSERT_EQUAL(1, CountPortal(Payload::AccountLinkStatusEvent));
  AssertLastLinkStatus(false);
  TEST_ASSERT_EQUAL_STRING("token", AuthToken.c_str());

  RunMain(700);
  TEST_ASSERT_EQUAL(1, CountPortal(Payload::AccountLinkStatusEvent));

  HubInfoCode = 200;
  RunMain(400);
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsLinked());
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsConnected());
  AssertLastLinkStatus(true);
}

TEST_CASE("a token rejected by the gateway assignment unlinks and drops the client", "[gateway]")
{
  Reset();
  AuthToken     = "token";
  AssignLcgCode = 401;
  ConnectEthernet();

  RunMain(60);

  TEST_ASSERT_EQUAL(1, Assigns.size());
  TEST_ASSERT_EQUAL(1, HubInfos.size());
  TEST_ASSERT_FALSE(GatewayConnectionManager::IsLinked());
  TEST_ASSERT_EQUAL(0, LiveClients);
  TEST_ASSERT_EQUAL(2, CountPortal(Payload::AccountLinkStatusEvent));  // Linked, then not
  AssertLastLinkStatus(false);
}

TEST_CASE("the rejection of a replaced token doesn't touch the new one", "[gateway]")
{
  Reset();
  AuthToken     = "old";
  AssignLcgCode = 401;
  OnAssignLcg   = [] {
    TEST_ASSERT_TRUE(GatewayConnectionManager::Link("123456") == AccountLinkResultCode::Success);
  };
  ConnectEthernet();
  for (int i = 0; i < 30 && Assigns.empty(); ++i) {
    RunMain(1);
  }
  TEST_ASSERT_EQUAL(1, Assigns.size());
  AssignLcgCode = 200;

  TEST_ASSERT_TRUE(GatewayConnectionManager::IsLinked());
  RunMain(25);
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsLinked());
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsConnected());
  TEST_ASSERT_EQUAL_STRING("linked", Assigns.back().c_str());
}

TEST_CASE("a route change reconnects the gateway without a network loss", "[gateway]")
{
  Reset();
  Air.push_back({
    .ssid = "home", .bssid = {1, 1, 1, 1, 1, 1}
  });
  WiFiManager::Save("home", "password");
  RunWiFiTask(1);
  WiFiLease(2);
  RunEvents();
  AuthToken = "token";
  RunMain(25);
  TEST_ASSERT_EQUAL(1, GatewayConnects);

  ConnectEthernet();
  RunMain(25);
  TEST_ASSERT_EQUAL(2, GatewayConnects);
  TEST_ASSERT_EQUAL(1, LiveClients);

  EthernetLink(false);
  RunEvents();
  RunMain(25);
  TEST_ASSERT_EQUAL(3, GatewayConnects);
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsConnected());
}

TEST_CASE("the main loop keeps the DNS servers in place", "[gateway]")
{
  Reset();
  ConnectEthernet();
  RenewLease("ETH_DEF", 9);
  RunMain(2);
  TEST_ASSERT_EQUAL(9, GlobalDns);
}

TEST_CASE("unlinking drops the connection and the token", "[gateway]")
{
  Reset();
  AuthToken = "token";
  ConnectEthernet();
  RunMain(25);
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsConnected());

  TEST_ASSERT_TRUE(GatewayConnectionManager::UnLink());
  TEST_ASSERT_FALSE(GatewayConnectionManager::IsLinked());
  RunMain(60);
  TEST_ASSERT_FALSE(GatewayConnectionManager::IsLinked());
  TEST_ASSERT_EQUAL(0, LiveClients);
  TEST_ASSERT_EQUAL_STRING("", AuthToken.c_str());
}

TEST_CASE("an unlink that can't be saved fails and leaves the hub linked", "[gateway]")
{
  Reset();
  AuthToken = "token";
  ConnectEthernet();
  RunMain(25);
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsConnected());

  FailTokenSave = true;
  TEST_ASSERT_FALSE(GatewayConnectionManager::UnLink());
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsLinked());
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsConnected());
  RunMain(25);
  TEST_ASSERT_EQUAL(1, GatewayConnects);  // Still the same session

  FailTokenSave = false;
  TEST_ASSERT_TRUE(GatewayConnectionManager::UnLink());
  TEST_ASSERT_FALSE(GatewayConnectionManager::IsLinked());
}

TEST_CASE("an expired Ethernet lease moves the gateway to WiFi, and back once renewed", "[gateway]")
{
  Reset();
  Air.push_back({
    .ssid = "home", .bssid = {1, 1, 1, 1, 1, 1}
  });
  WiFiManager::Save("home", "password");
  RunWiFiTask(1);
  WiFiLease(2);
  RunEvents();
  ConnectEthernet();
  AuthToken = "token";
  RunMain(25);
  TEST_ASSERT_EQUAL(1, GatewayConnects);

  ExpireLease("ETH_DEF");
  RunMain(25);
  TEST_ASSERT_EQUAL_STRING("WIFI_STA_DEF", DefaultNetif.c_str());
  TEST_ASSERT_EQUAL(2, GatewayConnects);
  TEST_ASSERT_TRUE(GatewayConnectionManager::IsConnected());

  EthernetLease(1);
  RunMain(25);
  TEST_ASSERT_EQUAL_STRING("ETH_DEF", DefaultNetif.c_str());
  TEST_ASSERT_EQUAL(3, GatewayConnects);
  TEST_ASSERT_EQUAL(1, LiveClients);
}
