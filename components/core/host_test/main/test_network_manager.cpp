// NetworkManager: the default interface, and lwIP's one DNS server list following it.
#include "host_fakes.h"

#include "unity.h"

#include "network/NetworkManager.h"
#include "wifi/WiFiManager.h"

using namespace HostFake;
using namespace OpenShock;
using Interface = NetworkManager::Interface;

static constexpr int kWiFiDns = 10;
static constexpr int kEthDns  = 20;

static void JoinWiFi()
{
  Air.push_back({
    .ssid = "home", .bssid = {1, 1, 1, 1, 1, 1}
  });
  WiFiManager::Save("home", "password");
  RunWiFiTask(1);
}

static void ConnectWiFi()
{
  JoinWiFi();
  WiFiLease(kWiFiDns);
  RunEvents();
}

static void ConnectEthernet()
{
  EthernetLink(true);
  RunEvents();
  EthernetLease(kEthDns);
  RunEvents();
}

static void AssertRoute(const char* netif, int dns)
{
  TEST_ASSERT_EQUAL_STRING(netif, DefaultNetif.c_str());
  TEST_ASSERT_EQUAL(dns, GlobalDns);
}

TEST_CASE("route and DNS fail over between Ethernet and WiFi", "[network]")
{
  Reset();
  ConnectWiFi();
  AssertRoute("WIFI_STA_DEF", kWiFiDns);

  ConnectEthernet();
  TEST_ASSERT_TRUE(NetworkManager::GetActive() == Interface::Ethernet);
  AssertRoute("ETH_DEF", kEthDns);

  EthernetLink(false);
  RunEvents();
  TEST_ASSERT_TRUE(NetworkManager::GetActive() == Interface::WiFi);
  AssertRoute("WIFI_STA_DEF", kWiFiDns);

  ConnectEthernet();
  AssertRoute("ETH_DEF", kEthDns);
}

TEST_CASE("a cable to a network without DHCP keeps WiFi's DNS", "[network]")
{
  Reset();
  ConnectWiFi();

  EthernetLink(true);
  RunEvents();

  AssertRoute("WIFI_STA_DEF", kWiFiDns);
}

TEST_CASE("standby WiFi joining and getting a lease keeps Ethernet's route and DNS", "[network]")
{
  Reset();
  ConnectEthernet();

  JoinWiFi();
  AssertRoute("ETH_DEF", kEthDns);  // Its DHCP starting emptied the list

  WiFiLease(kWiFiDns);
  RunEvents();
  AssertRoute("ETH_DEF", kEthDns);
}

TEST_CASE("the periodic refresh catches a lost event and a renewed lease", "[network]")
{
  Reset();
  ConnectWiFi();

  FailEventPost = true;
  EthernetLink(true);
  RunEvents();
  FailEventPost = false;
  TEST_ASSERT_EQUAL(0, GlobalDns);
  Now += 1000;
  NetworkManager::Update();
  AssertRoute("WIFI_STA_DEF", kWiFiDns);

  RenewLease("WIFI_STA_DEF", 11);
  NetworkManager::Update();
  TEST_ASSERT_EQUAL(kWiFiDns, GlobalDns);  // Once a second is enough
  Now += 1000;
  NetworkManager::Update();
  AssertRoute("WIFI_STA_DEF", 11);
}

TEST_CASE("without any network the refresh leaves the default alone", "[network]")
{
  Reset();
  Now += 1000;
  NetworkManager::Update();
  TEST_ASSERT_EQUAL_STRING("", DefaultNetif.c_str());
}
