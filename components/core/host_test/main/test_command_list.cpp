// Shocker command lists, with CommandHandler faked to count what gets through.
#include "unity.h"

#include "CommandHandler.h"
#include "message_handlers/ShockerCommandList.h"

#include <vector>

namespace Common = OpenShock::Serialization::Common;
namespace Types  = OpenShock::Serialization::Types;

static int s_executed = 0;

bool OpenShock::CommandHandler::HandleCommand(ShockerModelType, uint16_t, ShockerCommandType, uint8_t, uint16_t)
{
  ++s_executed;
  return true;
}

// `count` entries; they all point at one command when `shared`
static int Execute(std::size_t count, bool shared)
{
  flatbuffers::FlatBufferBuilder builder;
  std::vector<flatbuffers::Offset<Common::ShockerCommand>> commands;
  for (std::size_t i = 0; i < count; ++i) {
    commands.push_back(shared && i != 0 ? commands[0] : Common::CreateShockerCommand(builder, Types::ShockerModelType::CaiXianlin, static_cast<uint16_t>(i), Types::ShockerCommandType::Vibrate, 10, 300));
  }
  builder.Finish(Common::CreateShockerCommandList(builder, builder.CreateVector(commands)));

  s_executed = 0;
  OpenShock::MessageHandlers::HandleShockerCommandList(flatbuffers::GetRoot<Common::ShockerCommandList>(builder.GetBufferPointer()));
  return s_executed;
}

TEST_CASE("A command list at the limit runs whole", "[core][commands]")
{
  TEST_ASSERT_EQUAL(1, Execute(1, false));
  TEST_ASSERT_EQUAL(CONFIG_OPENSHOCK_RF_QUEUE_SIZE, Execute(CONFIG_OPENSHOCK_RF_QUEUE_SIZE, false));
}

TEST_CASE("A command list over the limit does not run at all", "[core][commands]")
{
  TEST_ASSERT_EQUAL(0, Execute(CONFIG_OPENSHOCK_RF_QUEUE_SIZE + 1, false));
  TEST_ASSERT_EQUAL(0, Execute(1000, true));
}
