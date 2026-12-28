// Shocker command lists as they arrive on the gateway and local websockets: oversize lists are rejected before dispatch.
#include "unity.h"

#include "CommandHandler.h"
#include "estop/EStopManager.h"
#include "message_handlers/impl/WSGateway.h"
#include "message_handlers/WebSocket.h"
#include "serialization/_fbs/GatewayToHubMessage_generated.h"
#include "serialization/_fbs/LocalToHubMessage_generated.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Handlers only pass the client along
class OpenShock::GatewayClient { };

using namespace OpenShock;
namespace Common  = OpenShock::Serialization::Common;
namespace Gateway = OpenShock::Serialization::Gateway;
namespace Local   = OpenShock::Serialization::Local;
namespace Types   = OpenShock::Serialization::Types;

static const std::size_t kMaxCommands = CONFIG_OPENSHOCK_RF_QUEUE_SIZE;

static std::vector<uint16_t> s_handledIds;

static uint32_t s_activations    = 0;
static bool s_tripDuringDispatch = false;

uint32_t EStopManager::ActivationCount()
{
  return s_activations;
}
bool EStopManager::IsEStopped()
{
  return false;
}

bool CommandHandler::HandleCommand(ShockerModelType, uint16_t shockerId, ShockerCommandType, uint8_t, uint16_t, uint32_t estopCount)
{
  if (estopCount != s_activations) {
    return false;
  }
  if (s_tripDuringDispatch) {
    ++s_activations;
  }
  s_handledIds.push_back(shockerId);
  return true;
}

void MessageHandlers::Server::_Private::HandlePing(GatewayClient&, const Gateway::GatewayToHubMessage*)
{
}
void MessageHandlers::Server::_Private::HandleTrigger(GatewayClient&, const Gateway::GatewayToHubMessage*)
{
}
void MessageHandlers::Server::_Private::HandleOtaUpdateRequest(GatewayClient&, const Gateway::GatewayToHubMessage*)
{
}

// `repeated` makes every entry an offset to one and the same command, which is how a small message carries a long list
static flatbuffers::Offset<Common::ShockerCommandList> buildList(flatbuffers::FlatBufferBuilder& fbb, std::size_t count, bool repeated)
{
  std::vector<flatbuffers::Offset<Common::ShockerCommand>> commands;
  for (std::size_t i = 0; i < count; ++i) {
    if (repeated && i > 0) {
      commands.push_back(commands.front());
    } else {
      commands.push_back(Common::CreateShockerCommand(fbb, Types::ShockerModelType::CaiXianlin, static_cast<uint16_t>(i), Types::ShockerCommandType::Vibrate, 10, 300));
    }
  }
  return Common::CreateShockerCommandListDirect(fbb, &commands);
}

static void sendGateway(std::size_t count, bool repeated)
{
  flatbuffers::FlatBufferBuilder fbb;
  auto list = buildList(fbb, count, repeated);
  fbb.Finish(Gateway::CreateGatewayToHubMessage(fbb, Gateway::GatewayToHubMessagePayload::Common_ShockerCommandList, list.Union()));
  TEST_ASSERT_LESS_OR_EQUAL(CONFIG_OPENSHOCK_GATEWAY_MAX_MESSAGE_SIZE, fbb.GetSize());  // Else it is refused for its size

  GatewayClient client;
  s_handledIds.clear();
  MessageHandlers::WebSocket::HandleGatewayBinary(client, std::span<const uint8_t>(fbb.GetBufferPointer(), fbb.GetSize()));
}

static void sendLocal(std::size_t count, bool repeated)
{
  flatbuffers::FlatBufferBuilder fbb;
  auto list = buildList(fbb, count, repeated);
  fbb.Finish(Local::CreateLocalToHubMessage(fbb, Local::LocalToHubMessagePayload::Common_ShockerCommandList, list.Union()));
  TEST_ASSERT_LESS_OR_EQUAL(CONFIG_OPENSHOCK_LOCAL_MAX_MESSAGE_SIZE, fbb.GetSize());

  s_handledIds.clear();
  MessageHandlers::WebSocket::HandleLocalBinary(0, std::span<const uint8_t>(fbb.GetBufferPointer(), fbb.GetSize()));
}

static void checkLimit(void (*send)(std::size_t count, bool repeated))
{
  send(0, false);
  TEST_ASSERT_EQUAL(0, s_handledIds.size());

  send(kMaxCommands, false);
  TEST_ASSERT_EQUAL(kMaxCommands, s_handledIds.size());
  for (std::size_t i = 0; i < kMaxCommands; ++i) {
    TEST_ASSERT_EQUAL(i, s_handledIds[i]);
  }
  send(kMaxCommands + 1, false);
  TEST_ASSERT_EQUAL(0, s_handledIds.size());

  send(kMaxCommands, true);
  TEST_ASSERT_EQUAL(kMaxCommands, s_handledIds.size());
  send(kMaxCommands + 1, true);
  TEST_ASSERT_EQUAL(0, s_handledIds.size());
  send(900, true);  // About what fits the message size limit
  TEST_ASSERT_EQUAL(0, s_handledIds.size());
}

TEST_CASE("Gateway command lists over the limit run nothing", "[core][command_list]")
{
  checkLimit(sendGateway);
}

TEST_CASE("Local command lists over the limit run nothing", "[core][command_list]")
{
  checkLimit(sendLocal);
}

TEST_CASE("A short E-Stop cancels the remainder of both local and gateway command lists", "[core][command_list]")
{
  for (auto send : {sendGateway, sendLocal}) {
    s_tripDuringDispatch = true;
    send(3, false);
    s_tripDuringDispatch = false;
    TEST_ASSERT_EQUAL(1, s_handledIds.size());
    send(3, false);
    TEST_ASSERT_EQUAL(3, s_handledIds.size());
  }
}
