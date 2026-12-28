// NetworkManager: the default interface, and lwIP's one DNS server list following it.
#include "host_fakes.h"

#include "unity.h"

#include "events/Events.h"
#include "network/NetworkManager.h"

#include <esp_eth.h>
#include <esp_netif.h>

using namespace HostFake;
using namespace OpenShock;
using Interface = NetworkManager::Interface;

static constexpr int kWiFiDns = 10;
static constexpr int kEthDns  = 20;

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

// One pass of the main loop, late enough for the periodic check
static void RunCheck()
{
  Now += 1000;
  NetworkManager::Update();
  RunEvents();
}

TEST_CASE("an address that arrives as the cable is pulled doesn't count", "[network]")
{
  Reset();
  ConnectWiFi();
  EthernetLink(true);
  RunEvents();

  // DHCP finishes on lwIP's task while the link loss is still queued
  EthernetLink(false);
  EthernetLease(kEthDns);
  RunEvents();
  TEST_ASSERT_FALSE(NetworkManager::IsEthernetConnected());
  AssertRoute("WIFI_STA_DEF", kWiFiDns);

  // The cable is back and DHCP starts over
  ConnectEthernet();
  AssertRoute("ETH_DEF", kEthDns);
}

TEST_CASE("an address that arrives as WiFi drops is nothing to fall back on", "[network]")
{
  Reset();
  JoinWiFi();
  DropWiFi();
  WiFiLease(kWiFiDns);
  RunEvents();
  TEST_ASSERT_FALSE(NetworkManager::HasIP());
}

TEST_CASE("a cable whose got-IP event was lost is used all the same", "[network]")
{
  Reset();
  ConnectWiFi();
  EthernetLink(true);
  RunEvents();

  // esp_netif reports an address once and doesn't retry a full queue
  EthernetLease(kEthDns);
  DropEvents();
  RunCheck();
  TEST_ASSERT_TRUE(NetworkManager::GetActive() == Interface::Ethernet);
  AssertRoute("ETH_DEF", kEthDns);
}

TEST_CASE("WiFi whose got-IP event was lost still takes over from the cable", "[network]")
{
  Reset();
  ConnectEthernet();
  JoinWiFi();
  FailEventPost = true;
  WiFiLease(kWiFiDns);
  RunEvents();
  FailEventPost = false;
  RunCheck();
  TEST_ASSERT_TRUE(NetworkManager::IsWiFiConnected());
  AssertRoute("ETH_DEF", kEthDns);

  EthernetLink(false);
  RunEvents();
  AssertRoute("WIFI_STA_DEF", kWiFiDns);
}

TEST_CASE("WiFi whose disconnect event was lost is nothing to fall back on", "[network]")
{
  Reset();
  ConnectWiFi();
  ConnectEthernet();
  FailEventPost = true;
  DropWiFi();
  RunEvents();
  FailEventPost = false;
  RunCheck();
  TEST_ASSERT_FALSE(NetworkManager::IsWiFiConnected());

  EthernetLink(false);
  RunEvents();
  TEST_ASSERT_FALSE(NetworkManager::HasIP());
}

TEST_CASE("an expired lease falls back within a second, without waiting for the event", "[network]")
{
  Reset();
  ConnectWiFi();
  ConnectEthernet();

  ExpireLease("ETH_DEF");
  RunCheck();
  TEST_ASSERT_TRUE(NetworkManager::GetActive() == Interface::WiFi);
  AssertRoute("WIFI_STA_DEF", kWiFiDns);

  // The event esp_netif sends two minutes later changes nothing any more
  IpEvents.clear();
  Post(IP_EVENT, IP_EVENT_ETH_LOST_IP);
  RunEvents();
  AssertRoute("WIFI_STA_DEF", kWiFiDns);
  TEST_ASSERT_TRUE(IpEvents.empty());

  EthernetLease(kEthDns);
  RunEvents();
  AssertRoute("ETH_DEF", kEthDns);
}

TEST_CASE("the periodic check doesn't bring back a link that is just going down", "[network]")
{
  Reset();
  ConnectEthernet();

  // The main task runs between NetworkManager's handler of the event and the one that takes the interface down
  OnEthernetDown = [] {
    Now += 1000;
    NetworkManager::Update();
  };
  EthernetLink(false);
  RunEvents();
  TEST_ASSERT_FALSE(NetworkManager::HasIP());
  TEST_ASSERT_TRUE((IpEvents.back() == IpEvent {OPENSHOCK_EVENT_NETWORK_DOWN, 0}));
}

TEST_CASE("network events tell every change once, and a refused one is sent again", "[network]")
{
  Reset();
  IpEvents.clear();
  constexpr uint8_t kWiFi     = 1;
  constexpr uint8_t kEthernet = 2;

  ConnectWiFi();
  TEST_ASSERT_TRUE(
    (IpEvents
     == std::vector<IpEvent> {
       {    OPENSHOCK_EVENT_NETWORK_UP, kWiFi},
       {OPENSHOCK_EVENT_NETWORK_GOT_IP, kWiFi}
  })
  );
  IpEvents.clear();
  ConnectEthernet();
  TEST_ASSERT_TRUE(
    (IpEvents
     == std::vector<IpEvent> {
       {OPENSHOCK_EVENT_NETWORK_GOT_IP, kEthernet}
  })
  );
  IpEvents.clear();
  EthernetLink(false);
  RunEvents();
  TEST_ASSERT_TRUE(
    (IpEvents
     == std::vector<IpEvent> {
       {OPENSHOCK_EVENT_NETWORK_GOT_IP, kWiFi}
  })
  );
  IpEvents.clear();
  RunCheck();
  TEST_ASSERT_TRUE(IpEvents.empty());

  // Without this the status LED would go on showing a hub that is online
  FailEventPost = true;
  DropWiFi();
  RunEvents();
  RunCheck();
  TEST_ASSERT_TRUE(IpEvents.empty());
  FailEventPost = false;
  RunCheck();
  RunCheck();
  TEST_ASSERT_TRUE(
    (IpEvents
     == std::vector<IpEvent> {
       {OPENSHOCK_EVENT_NETWORK_DOWN, 0}
  })
  );
}

TEST_CASE("a stopped Ethernet driver releases the route even without a disconnect", "[network]")
{
  Reset();
  ConnectWiFi();
  ConnectEthernet();
  Post(ETH_EVENT, ETHERNET_EVENT_STOP);
  RunEvents();
  RunCheck();
  TEST_ASSERT_FALSE(NetworkManager::IsEthernetConnected());
  AssertRoute("WIFI_STA_DEF", kWiFiDns);
}
