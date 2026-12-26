// WiFiManager and WiFiScanManager: hidden networks, a user's disconnect, and which scans count.
#include "host_fakes.h"

#include "unity.h"

#include "wifi/WiFiManager.h"
#include "wifi/WiFiScanManager.h"

#include <algorithm>
#include <cstring>

using namespace HostFake;
using namespace OpenShock;
using EventType = Serialization::Types::WifiNetworkEventType;
using Payload   = Serialization::Local::HubToLocalMessagePayload;

static const AccessPoint kHome {
  .ssid = "home", .bssid = {1, 1, 1, 1, 1, 1},
       .rssi = -40
};
static const AccessPoint kOffice {
  .ssid = "office", .bssid = {2, 2, 2, 2, 2, 2},
       .rssi = -60
};
static const AccessPoint kCellar {
  .ssid = "cellar", .bssid = {3, 3, 3, 3, 3, 3},
       .hidden = true, .rssi = -50
};

static void Save(uint8_t id, const char* ssid)
{
  Credentials.emplace_back(id, ssid, "password");
}

static bool Listed(const char* ssid)
{
  auto networks = WiFiManager::GetDiscoveredWiFiNetworks();
  return std::ranges::any_of(networks, [ssid](const WiFiNetwork& net) { return std::strcmp(net.ssid, ssid) == 0; });
}

// While connected, the WiFi task starts no scans of its own
static void ScanWhileConnected()
{
  WiFiScanManager::StartScan();
  RunEvents();
  RunWiFiTask(1);
}

TEST_CASE("a saved visible network connects by itself", "[wifi]")
{
  Reset();
  Save(1, "home");
  Air = {kHome, kOffice};

  RunWiFiTask(2);

  TEST_ASSERT_EQUAL_STRING("home", ConnectedSSID().c_str());
  TEST_ASSERT_TRUE(WiFiManager::IsConnected());
}

TEST_CASE("connecting to a hidden network that was scanned unnamed keeps the connection", "[wifi]")
{
  Reset();
  Air = {kCellar};
  RunWiFiTask(2);
  TEST_ASSERT_TRUE(Listed(""));
  Portal.clear();

  TEST_ASSERT_TRUE(WiFiManager::Save("cellar", "password"));
  RunWiFiTask(3);

  TEST_ASSERT_EQUAL_STRING("cellar", ConnectedSSID().c_str());
  TEST_ASSERT_TRUE(WiFiManager::IsConnected());
  TEST_ASSERT_EQUAL(0, Disconnects);
  auto connected = NetworkEvents(EventType::Connected);
  TEST_ASSERT_EQUAL(1, connected.size());
  TEST_ASSERT_EQUAL_STRING("cellar", connected[0].ssid.c_str());
  TEST_ASSERT_TRUE(connected[0].saved);

  WiFiNetwork network;
  TEST_ASSERT_TRUE(WiFiManager::GetConnectedNetwork(network));
  TEST_ASSERT_EQUAL_STRING("cellar", network.ssid);
}

TEST_CASE("a hidden network connected to without being scanned is reported and listed", "[wifi]")
{
  Reset();
  TEST_ASSERT_TRUE(WiFiManager::Save("cellar", "password"));
  Air = {kCellar};

  RunWiFiTask(1);

  TEST_ASSERT_EQUAL_STRING("cellar", ConnectedSSID().c_str());
  TEST_ASSERT_EQUAL(1, NetworkEvents(EventType::Connected).size());
  TEST_ASSERT_TRUE(Listed("cellar"));
}

TEST_CASE("a hub that knows only a hidden network finds it after a reboot", "[wifi]")
{
  Reset();
  Save(1, "cellar");
  Air = {kHome, kCellar};

  RunWiFiTask(2);

  TEST_ASSERT_EQUAL_STRING("cellar", ConnectedSSID().c_str());
}

TEST_CASE("a hidden network's name survives rescans, so it reconnects like any other", "[wifi]")
{
  Reset();
  Save(1, "cellar");
  Air = {kCellar};
  RunWiFiTask(2);

  ScanWhileConnected();
  ScanWhileConnected();
  TEST_ASSERT_TRUE(Listed("cellar"));
  TEST_ASSERT_FALSE(Listed(""));

  Connects.clear();
  DropWiFi();
  RunEvents();
  RunWiFiTask(1);
  TEST_ASSERT_EQUAL(1, Connects.size());
  TEST_ASSERT_EQUAL_STRING("cellar", ConnectedSSID().c_str());
}

TEST_CASE("guesses at an unnamed network take turns, back off and stay out of the portal", "[wifi]")
{
  Reset();
  Save(1, "home");
  Save(2, "office");
  Air = {kCellar};  // Somebody else's

  RunWiFiTask(100);

  TEST_ASSERT_GREATER_OR_EQUAL(4, Connects.size());
  TEST_ASSERT_LESS_OR_EQUAL(8, Connects.size());  // 2 s, 4 s, 8 s, 16 s, 32 s, 60 s apart
  TEST_ASSERT_TRUE(Connects[0] != Connects[1]);
  TEST_ASSERT_TRUE(Connects[0] == Connects[2]);
  TEST_ASSERT_EQUAL(0, CountPortal(Payload::ErrorMessage));
  TEST_ASSERT_EQUAL(0, NetworkEvents(EventType::Disconnected).size());
}

TEST_CASE("without an unnamed network in range nothing is guessed", "[wifi]")
{
  Reset();
  Save(1, "cellar");
  Air = {kOffice};

  RunWiFiTask(100);

  TEST_ASSERT_EQUAL(0, Connects.size());
}

TEST_CASE("a user's disconnect holds until they connect again", "[wifi]")
{
  Reset();
  Save(1, "home");
  Air = {kHome};
  RunWiFiTask(2);
  TEST_ASSERT_TRUE(WiFiManager::IsConnected());
  Connects.clear();

  WiFiManager::Disconnect();
  RunEvents();
  RunWiFiTask(300);
  RunWiFiTask(300);
  TEST_ASSERT_EQUAL(0, Connects.size());
  TEST_ASSERT_FALSE(WiFiManager::IsConnected());

  TEST_ASSERT_TRUE(WiFiManager::Connect("home"));
  RunWiFiTask(1);
  TEST_ASSERT_TRUE(WiFiManager::IsConnected());

  // And from here on a lost link comes back by itself
  DropWiFi();
  RunEvents();
  RunWiFiTask(3);
  TEST_ASSERT_TRUE(WiFiManager::IsConnected());
}

TEST_CASE("a disconnect stops the attempt that is just starting", "[wifi]")
{
  Reset();
  Save(1, "home");
  Air             = {kHome};
  OnWiFiSetConfig = [] {
    WiFiManager::Disconnect();
  };

  RunWiFiTask(10);

  TEST_ASSERT_EQUAL(1, Connects.size());
  TEST_ASSERT_FALSE(WiFiManager::IsConnected());
  TEST_ASSERT_EQUAL_STRING("", ConnectedSSID().c_str());
}

TEST_CASE("saving without connecting leaves a disconnect in place", "[wifi]")
{
  Reset();
  Air = {kHome};
  WiFiManager::Disconnect();

  TEST_ASSERT_TRUE(WiFiManager::Save("home", "password", false));
  RunWiFiTask(10);
  TEST_ASSERT_EQUAL(0, Connects.size());

  TEST_ASSERT_TRUE(WiFiManager::Save("home", "password", true));
  RunWiFiTask(1);
  TEST_ASSERT_TRUE(WiFiManager::IsConnected());
}

TEST_CASE("forgetting the connected network lets another saved one take over", "[wifi]")
{
  Reset();
  Save(1, "home");
  Save(2, "office");
  Air = {kHome, kOffice};
  RunWiFiTask(2);
  TEST_ASSERT_EQUAL_STRING("home", ConnectedSSID().c_str());

  TEST_ASSERT_TRUE(WiFiManager::Forget("home"));
  RunEvents();
  RunWiFiTask(2);

  TEST_ASSERT_EQUAL_STRING("office", ConnectedSSID().c_str());
}

TEST_CASE("only completed scans count a network as missed", "[wifi]")
{
  Reset();
  Save(1, "home");
  Air = {kHome, kOffice};
  RunWiFiTask(2);
  TEST_ASSERT_TRUE(Listed("office"));
  Portal.clear();

  FailScanStart = true;
  for (int i = 0; i < 4; ++i) {
    ScanWhileConnected();
  }
  FailScanStart = false;
  FailScan      = true;
  for (int i = 0; i < 4; ++i) {
    ScanWhileConnected();
  }
  FailScan = false;
  for (int i = 0; i < 4; ++i) {
    WiFiScanManager::StartScan();
    TEST_ASSERT_TRUE(WiFiScanManager::AbortScan());
    RunEvents();
    RunWiFiTask(1);
  }
  TEST_ASSERT_TRUE(Listed("office"));
  TEST_ASSERT_TRUE(Listed("home"));
  TEST_ASSERT_EQUAL(0, NetworkEvents(EventType::Lost).size());

  Air = {kHome};
  ScanWhileConnected();
  ScanWhileConnected();
  TEST_ASSERT_TRUE(Listed("office"));
  ScanWhileConnected();
  TEST_ASSERT_FALSE(Listed("office"));
  TEST_ASSERT_TRUE(Listed("home"));
  auto lost = NetworkEvents(EventType::Lost);
  TEST_ASSERT_EQUAL(1, lost.size());
  TEST_ASSERT_EQUAL_STRING("office", lost[0].ssid.c_str());
}

TEST_CASE("a scan the driver gave up on reports an error and frees the scanner", "[wifi]")
{
  Reset();
  Save(1, "home");
  Air = {kHome};
  RunWiFiTask(2);
  Portal.clear();

  FailScan = true;
  ScanWhileConnected();

  TEST_ASSERT_FALSE(WiFiScanManager::IsScanning());
  TEST_ASSERT_EQUAL(2, CountPortal(Payload::WifiScanStatusMessage));
  TEST_ASSERT_TRUE(Portal.back().get()->payload_as_WifiScanStatusMessage()->status() == WiFiScanStatus::Error);
}
