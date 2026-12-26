// Bounds on what comes in from the backend and gateway, and on what goes out to the portal.
#include "host_fakes.h"

#include "unity.h"

#include "message_handlers/ShockerCommandList.h"
#include "serialization/JsonAPI.h"
#include "serialization/WSLocal.h"
#include "wifi/WiFiNetwork.h"
#include "json/Json.h"

#include <cstdio>
#include <string>

using namespace HostFake;
using namespace OpenShock;
namespace Common = Serialization::Common;
namespace Types  = Serialization::Types;

static constexpr size_t kLimit = CONFIG_OPENSHOCK_MAX_COMMANDS_PER_MESSAGE;

static void Handle(flatbuffers::FlatBufferBuilder& builder, const std::vector<flatbuffers::Offset<Common::ShockerCommand>>& commands)
{
  builder.Finish(Common::CreateShockerCommandListDirect(builder, &commands));
  const auto* list = flatbuffers::GetRoot<Common::ShockerCommandList>(builder.GetBufferPointer());
  MessageHandlers::HandleShockerCommandList(list);
}

static flatbuffers::Offset<Common::ShockerCommand> Command(flatbuffers::FlatBufferBuilder& builder, uint16_t id)
{
  return Common::CreateShockerCommand(builder, Types::ShockerModelType::CaiXianlin, id, Types::ShockerCommandType::Vibrate, 10, 300);
}

TEST_CASE("a command list up to the limit runs in order, a longer one not at all", "[messages]")
{
  for (size_t count : {size_t {1}, kLimit, kLimit + 1}) {
    Commands.clear();
    flatbuffers::FlatBufferBuilder builder;
    std::vector<flatbuffers::Offset<Common::ShockerCommand>> commands;
    for (size_t i = 0; i < count; ++i) {
      commands.push_back(Command(builder, static_cast<uint16_t>(i)));
    }
    Handle(builder, commands);

    TEST_ASSERT_EQUAL(count > kLimit ? 0 : count, Commands.size());
    for (size_t i = 0; i < Commands.size(); ++i) {
      TEST_ASSERT_EQUAL(i, Commands[i]);
    }
  }
}

TEST_CASE("many entries sharing one command are bounded too", "[messages]")
{
  Commands.clear();
  flatbuffers::FlatBufferBuilder builder;
  std::vector<flatbuffers::Offset<Common::ShockerCommand>> commands(5000, Command(builder, 1));
  Handle(builder, commands);
  TEST_ASSERT_EQUAL(0, Commands.size());
}

static std::optional<Serialization::JsonAPI::HubInfoResponse> ParseHubInfo(const char* shockers)
{
  std::string json = std::string(R"({"data":{"id":"hub","name":"Hub","shockers":[)") + shockers + "]}}";
  JSON::JsonDocument doc;
  TEST_ASSERT_TRUE(doc.parse(json));
  return Serialization::JsonAPI::ParseHubInfoJsonResponse(200, doc.root());
}

TEST_CASE("a shocker model this firmware doesn't know is skipped", "[messages]")
{
  auto info = ParseHubInfo(R"({"id":"a","rfId":1,"model":"CaiXianlin"},{"id":"b","rfId":2,"model":"Next2030"},{"id":"c","rfId":3,"model":"PetTrainer"})");
  TEST_ASSERT_TRUE(info.has_value());
  TEST_ASSERT_EQUAL(2, info->shockers.size());
  TEST_ASSERT_EQUAL_STRING("a", info->shockers[0].id.c_str());
  TEST_ASSERT_EQUAL_STRING("c", info->shockers[1].id.c_str());
}

TEST_CASE("hub info with a malformed shocker is still refused", "[messages]")
{
  TEST_ASSERT_FALSE(ParseHubInfo(R"({"id":"a","rfId":70000,"model":"CaiXianlin"})").has_value());
  TEST_ASSERT_FALSE(ParseHubInfo(R"({"id":"a","rfId":1,"model":5})").has_value());
}

TEST_CASE("a long network list goes out in bounded messages, in order", "[messages]")
{
  std::vector<WiFiNetwork> networks;
  for (int i = 0; i < 40; ++i) {
    WiFiNetwork net;
    std::snprintf(net.ssid, sizeof(net.ssid), "%032d", i);  // The longest there is
    networks.push_back(net);
  }

  Portal.clear();
  auto send = [](std::span<const uint8_t> data) {
    Portal.push_back({.data = std::vector<uint8_t>(data.begin(), data.end())});
    return true;
  };
  TEST_ASSERT_TRUE(Serialization::Local::SerializeWiFiNetworksEvent(Types::WifiNetworkEventType::Discovered, networks, send));

  TEST_ASSERT_EQUAL(3, Portal.size());
  for (const Message& message : Portal) {
    TEST_ASSERT_LESS_OR_EQUAL(128 + 16 * 112, message.data.size());  // What its buffer is allocated with
  }
  auto events = NetworkEvents(Types::WifiNetworkEventType::Discovered);
  TEST_ASSERT_EQUAL(40, events.size());
  for (size_t i = 0; i < events.size(); ++i) {
    TEST_ASSERT_EQUAL_STRING(networks[i].ssid, events[i].ssid.c_str());
  }

  // A message that can't be sent fails the whole, but the others still go out
  int calls          = 0;
  auto failFirstSend = [&calls](std::span<const uint8_t>) {
    return ++calls != 1;
  };
  TEST_ASSERT_FALSE(Serialization::Local::SerializeWiFiNetworksEvent(Types::WifiNetworkEventType::Discovered, networks, failFirstSend));
  TEST_ASSERT_EQUAL(3, calls);
}
