// Messages to the captive portal's web UI.
#include "unity.h"

#include "config/Wire.h"
#include "serialization/WSLocal.h"
#include "wifi/WiFiNetwork.h"

#include "serialization/_fbs/HubToLocalMessage_generated.h"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace OpenShock;
namespace Local = OpenShock::Serialization::Local;
namespace Types = OpenShock::Serialization::Types;

flatbuffers::Offset<Serialization::Configuration::HubConfig> Config::GetAsFlatBuffer(flatbuffers::FlatBufferBuilder& builder, bool)
{
  return Serialization::Configuration::CreateHubConfig(builder);
}

static std::vector<WiFiNetwork> MakeNetworks(std::size_t count)
{
  std::vector<WiFiNetwork> networks(count);
  for (std::size_t i = 0; i < count; ++i) {
    snprintf(networks[i].ssid, sizeof(networks[i].ssid), "network-%03u-with-a-long-name", static_cast<unsigned>(i % 1000));
    networks[i].bssid[5] = static_cast<uint8_t>(i);
  }
  return networks;
}

TEST_CASE("A long network list is split without losing any", "[core][local]")
{
  for (std::size_t count : {std::size_t {0}, std::size_t {1}, std::size_t {16}, std::size_t {17}, std::size_t {100}}) {
    const auto networks  = MakeNetworks(count);
    std::size_t received = 0;
    std::size_t messages = 0;
    bool ok              = Local::SerializeWiFiNetworksEvent(Types::WifiNetworkEventType::Discovered, networks, [&](std::span<const uint8_t> data) {
      ++messages;
      TEST_ASSERT_LESS_THAN(2048, data.size());
      flatbuffers::Verifier verifier(data.data(), data.size());
      TEST_ASSERT_TRUE(Local::VerifyHubToLocalMessageBuffer(verifier));
      const auto* event = Local::GetHubToLocalMessage(data.data())->payload_as_WifiNetworkEvent();
      TEST_ASSERT_NOT_NULL(event);
      TEST_ASSERT_TRUE(event->event_type() == Types::WifiNetworkEventType::Discovered);
      for (const auto* network : *event->networks()) {
        TEST_ASSERT_EQUAL_STRING(networks[received].ssid, network->ssid()->c_str());
        ++received;
      }
      return true;
    });
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL(count, received);
    TEST_ASSERT_EQUAL(count == 0 ? 1 : (count + 15) / 16, messages);
  }
}

TEST_CASE("A failed send ends a split network list", "[core][local]")
{
  int messages = 0;
  TEST_ASSERT_FALSE(Local::SerializeWiFiNetworksEvent(Types::WifiNetworkEventType::Discovered, MakeNetworks(40), [&](std::span<const uint8_t>) {
    ++messages;
    return false;
  }));
  TEST_ASSERT_EQUAL(1, messages);
}

TEST_CASE("The Ready message says whether the board's pins are fixed", "[core][local]")
{
  // The test board has an RF pin
  TEST_ASSERT_TRUE(Local::SerializeReadyMessage(nullptr, false, [](std::span<const uint8_t> data) {
    const auto* ready = Local::GetHubToLocalMessage(data.data())->payload_as_ReadyMessage();
    TEST_ASSERT_NOT_NULL(ready);
    TEST_ASSERT_TRUE(ready->has_standardized_pins());
    return true;
  }));
}
