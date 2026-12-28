// CommandHandler::Init() without a usable TX pin or a config that saves: main.cpp restarts the hub when Init() fails, so
// these must leave RF off and let setup finish, or the hub never gets to where the pin can be fixed.
#include "unity.h"

#include "BoardDescriptor.h"
#include "fresh_command_handler.h"
#include "host_fakes.h"
#include "radio/rmt/PulseTiming.h"

using namespace OpenShock;

namespace {
  const gpio_num_t kInputOnlyPin = static_cast<gpio_num_t>(34);
  const gpio_num_t kDefaultPin   = static_cast<gpio_num_t>(25);
  const gpio_num_t kFreePin      = static_cast<gpio_num_t>(26);  // 13 and 14 belong to the real E-Stop fixture

  // A hub about to boot, with this board default and saved pin
  struct Hub {
    BoardDescriptor& board;
    int8_t oldDefault;

    Hub(gpio_num_t boardDefault, gpio_num_t savedPin)
      : board(const_cast<BoardDescriptor&>(Board::Get()))  // Read-only to everyone but Board::Init(); the object isn't const
      , oldDefault(board.rfTxGpio)
    {
      HostFake::Reset();
      board.rfTxGpio     = static_cast<int8_t>(boardDefault);
      HostFake::RfConfig = {.txPin = savedPin, .keepAliveEnabled = false};
    }
    ~Hub()
    {
      FreshCommandHandler::SimulateRestart();
      board.rfTxGpio = oldDefault;
      HostFake::Reset();
    }
  };
}  // namespace

static void assertRfOff(int channelsBefore)
{
  TEST_ASSERT_FALSE(FreshCommandHandler::Ok());
  TEST_ASSERT_EQUAL(channelsBefore, HostFake::LiveRmtChannels);
  TEST_ASSERT_FALSE(FreshCommandHandler::HandleCommand(ShockerModelType::Petrainer, 1, ShockerCommandType::Vibrate, 10, 300));
}

// RF comes back once the pin saves, and not before
static void assertRecovers(int channelsBefore)
{
  const gpio_num_t before = HostFake::RfConfig.txPin;

  HostFake::FailPinSave = true;
  TEST_ASSERT_EQUAL(SetGPIOResultCode::InternalError, FreshCommandHandler::SetRfTxPin(kFreePin));
  TEST_ASSERT_EQUAL(before, HostFake::RfConfig.txPin);
  assertRfOff(channelsBefore);

  HostFake::FailPinSave = false;
  TEST_ASSERT_EQUAL(SetGPIOResultCode::Success, FreshCommandHandler::SetRfTxPin(kFreePin));
  TEST_ASSERT_TRUE(FreshCommandHandler::Ok());

  FreshCommandHandler::SimulateRestart();
  TEST_ASSERT_TRUE(FreshCommandHandler::Init());
  TEST_ASSERT_TRUE(FreshCommandHandler::Ok());
  TEST_ASSERT_EQUAL(kFreePin, HostFake::RfConfig.txPin);
}

TEST_CASE("Init restores the saved RF skew", "[device_control][command][init]")
{
  Hub hub(kDefaultPin, kFreePin);
  HostFake::RfConfig.skewUs = -50;
  TEST_ASSERT_TRUE(FreshCommandHandler::Init());
  TEST_ASSERT_EQUAL_INT(-50, Rmt::GetSkewUs());
  Rmt::SetSkewUs(0);
}

TEST_CASE("Init without any valid TX pin and no working config leaves RF off", "[device_control][command][init]")
{
  for (gpio_num_t saved : {GPIO_NUM_NC, kInputOnlyPin}) {
    Hub hub(GPIO_NUM_NC, saved);
    const int channels    = HostFake::LiveRmtChannels;
    HostFake::FailPinSave = true;

    TEST_ASSERT_TRUE(FreshCommandHandler::Init());
    assertRfOff(channels);
    TEST_ASSERT_EQUAL(saved, HostFake::RfConfig.txPin);
    assertRecovers(channels);
  }
}

TEST_CASE("Init leaves RF off when the default TX pin can't be saved", "[device_control][command][init]")
{
  Hub hub(kDefaultPin, kInputOnlyPin);
  const int channels    = HostFake::LiveRmtChannels;
  HostFake::FailPinSave = true;

  TEST_ASSERT_TRUE(FreshCommandHandler::Init());
  assertRfOff(channels);
  TEST_ASSERT_EQUAL(kInputOnlyPin, HostFake::RfConfig.txPin);
  assertRecovers(channels);
}

TEST_CASE("Init repairs an invalid TX pin when the config saves", "[device_control][command][init]")
{
  {
    Hub hub(kDefaultPin, kInputOnlyPin);
    TEST_ASSERT_TRUE(FreshCommandHandler::Init());
    TEST_ASSERT_TRUE(FreshCommandHandler::Ok());
    TEST_ASSERT_EQUAL(kDefaultPin, HostFake::RfConfig.txPin);
  }
  {
    Hub hub(GPIO_NUM_NC, kInputOnlyPin);
    TEST_ASSERT_TRUE(FreshCommandHandler::Init());
    TEST_ASSERT_FALSE(FreshCommandHandler::Ok());
    TEST_ASSERT_EQUAL(GPIO_NUM_NC, HostFake::RfConfig.txPin);  // No longer blocks the E-Stop from using that pin
  }
}

TEST_CASE("Init only saves the TX pin when it changes", "[device_control][command][init]")
{
  Hub hub(GPIO_NUM_NC, GPIO_NUM_NC);
  int saves              = 0;
  HostFake::OnConfigSave = [&] {
    ++saves;
  };
  TEST_ASSERT_TRUE(FreshCommandHandler::Init());
  TEST_ASSERT_EQUAL(0, saves);
}

TEST_CASE("Init still fails when the transmitter can't be created", "[device_control][command][init]")
{
  Hub hub(kDefaultPin, kDefaultPin);
  HostFake::FailRmtChannel = true;
  TEST_ASSERT_FALSE(FreshCommandHandler::Init());
}

TEST_CASE("An outstanding sender prevents releasing the RF pin", "[device_control][command][init]")
{
  Hub hub(GPIO_NUM_4, GPIO_NUM_4);
  TEST_ASSERT_TRUE(FreshCommandHandler::Init());
  TEST_ASSERT_EQUAL(SetGPIOResultCode::InternalError, FreshCommandHandler::MoveWhileSending(GPIO_NUM_25));
  TEST_ASSERT_TRUE(FreshCommandHandler::Ok());
  TEST_ASSERT_EQUAL(GPIO_NUM_4, HostFake::RfConfig.txPin);
  TEST_ASSERT_EQUAL(SetGPIOResultCode::Success, FreshCommandHandler::SetRfTxPin(GPIO_NUM_25));
}
