// The real EStopManager: its sampling task, its setters and who may own which pin. Like CommandHandler it is a
// process-wide singleton, so every test starts from resetEStop(): enabled, idle, latching, on kPin.
#include "unity.h"

#include "BoardDescriptor.h"
#include "CommandHandler.h"
#include "estop/EStopStateMachine.h"
#include "host_fakes.h"
#include "PinOwnership.h"
#include "real_estop_manager.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <vector>

using namespace OpenShock;

namespace {
  const gpio_num_t kPin      = static_cast<gpio_num_t>(13);
  const gpio_num_t kOtherPin = static_cast<gpio_num_t>(14);
  const gpio_num_t kRfPin    = static_cast<gpio_num_t>(4);
  const gpio_num_t kLedPin   = static_cast<gpio_num_t>(27);
  const int kSampleMs        = CONFIG_OPENSHOCK_ESTOP_POLL_INTERVAL_MS;
  const int kDebounce        = EStopStateMachine::kCheckCount;

  struct Run {
    int level;
    int samples;
  };
}  // namespace

static TaskHandle_t estopTask()
{
  return HostFake::FindTask("EStopManager");
}

// Runs the E-Stop task over `runs` of samples, calling `each` before every one of them.
static void sampleRuns(std::vector<Run> runs, std::function<void(int)> each = nullptr)
{
  TaskHandle_t task = estopTask();
  TEST_ASSERT_NOT_NULL(task);

  size_t run = 0;
  int index  = 0;
  int taken  = 0;

  HostFake::OnGpioSample = [&] {
    while (run < runs.size() && taken == runs[run].samples) {
      ++run;
      taken = 0;
    }
    if (run == runs.size()) {
      throw HostFake::TaskBlocked {};
    }
    if (each) {
      each(index);
    }
    ++index;
    ++taken;
    return runs[run].level;
  };
  HostFake::RunTask(task, 0);
  HostFake::OnGpioSample = nullptr;
}

static void resetEStop()
{
  static bool initialized = false;

  HostFake::Reset();
  // The real manager outlives the fake store, including a latched stop
  // that needs its original input to restart and clear.
  HostFake::EStopCfg.gpioPin  = PinOwnership::Read().liveEStop;
  HostFake::EStopCfg.latching = true;  // Reset() put the config back to defaults
  HostFake::RfConfig.txPin    = kRfPin;
  if (!initialized) {
    initialized = true;
    // Simulate legacy NVS assigning an enabled safety input to a fixed LED.
    auto& board                = const_cast<BoardDescriptor&>(Board::Get());
    const auto oldLed          = board.ledGpio;
    board.ledGpio              = kLedPin;
    HostFake::EStopCfg.enabled = true;
    HostFake::EStopCfg.gpioPin = kLedPin;
    const bool started         = RealEStopManager::Init();
    board.ledGpio              = oldLed;
    TEST_ASSERT_TRUE(started);
    TEST_ASSERT_TRUE(RealEStopManager::IsEStopped());
    TEST_ASSERT_TRUE(HostFake::ConfiguredPins.empty());
    TEST_ASSERT_FALSE(RealEStopManager::SetEStopEnabled(false));
    TEST_ASSERT_TRUE(RealEStopManager::SetEStopPin(kPin));
    TEST_ASSERT_NOT_NULL(estopTask());
    TEST_ASSERT_TRUE(RealEStopManager::IsEStopped());
    sampleRuns({
      {1, 1}
    });
    TEST_ASSERT_FALSE(RealEStopManager::IsEStopped());
  }

  if (RealEStopManager::IsEStopped()) {
    if (estopTask() == nullptr) {
      TEST_ASSERT_TRUE(RealEStopManager::SetEStopEnabled(true));
    }
    sampleRuns({
      {0, kDebounce + 1},
      {1, kDebounce + 1}
    });
  }
  TEST_ASSERT_FALSE(RealEStopManager::IsEStopped());
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopLatching(true));
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopPin(kPin));
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopEnabled(true));
  sampleRuns({
    {1, 1}
  });  // Publishes anything still pending

  HostFake::EStopEvents.clear();
  HostFake::ConfiguredPins.clear();
  HostFake::ReleasedPins.clear();
}

static bool contains(const std::vector<gpio_num_t>& pins, gpio_num_t pin)
{
  return std::ranges::find(pins, pin) != pins.end();
}

TEST_CASE("EStopManager counts activations, however short", "[device_control][estop][manager]")
{
  resetEStop();
  const uint32_t before = RealEStopManager::ActivationCount();

  sampleRuns({
    {0,         1},
    {1, kDebounce}
  });
  TEST_ASSERT_FALSE(RealEStopManager::IsEStopped());
  TEST_ASSERT_EQUAL_UINT32(before + 1, RealEStopManager::ActivationCount());

  RealEStopManager::SoftwareTrigger();
  TEST_ASSERT_TRUE(RealEStopManager::IsEStopped());
  sampleRuns({
    {0, kDebounce + 1},
    {1, kDebounce + 1}
  });
  TEST_ASSERT_FALSE(RealEStopManager::IsEStopped());
  TEST_ASSERT_EQUAL_UINT32(before + 2, RealEStopManager::ActivationCount());
}

TEST_CASE("EStopManager keeps sampling while the event queue is full", "[device_control][estop][manager]")
{
  resetEStop();

  // Trip and clear against a full queue, then press again: every sample still comes 5 ms after the last one.
  HostFake::FailEventPost = true;
  int64_t last            = 0;
  bool onTime             = true;
  bool trippedAgain       = false;
  sampleRuns(
    {
      {0,         1},
      {1, kDebounce},
      {1,         5},
      {0,         3}
  },
    [&](int index) {
    onTime = onTime && (index == 0 || HostFake::Now - last == kSampleMs);
    last   = HostFake::Now;
    if (index == kDebounce + 7) {
      trippedAgain = RealEStopManager::IsEStopped();  // One sample after the second press
    }
  }
  );
  TEST_ASSERT_TRUE(onTime);
  TEST_ASSERT_TRUE(trippedAgain);
  TEST_ASSERT_EQUAL(0, HostFake::LastEStopPostTimeout);
  TEST_ASSERT_TRUE(HostFake::EStopEvents.empty());

  // Published once there is room again
  HostFake::FailEventPost = false;
  sampleRuns({
    {0, 2}
  });
  TEST_ASSERT_EQUAL(1, HostFake::EStopEvents.size());
  TEST_ASSERT_TRUE(HostFake::EStopEvents[0] == EStopState::Active);
}

TEST_CASE("EStopManager doesn't bunch samples up after a stall", "[device_control][estop][manager]")
{
  resetEStop();

  // Released right as the task stalls for longer than the debounce. The release must still last the full debounce.
  int64_t releasedAt = 0;
  int64_t clearedAt  = 0;
  sampleRuns(
    {
      {0,             5},
      {1, kDebounce * 3}
  },
    [&](int index) {
    if (index == 5) {
      releasedAt = HostFake::Now;
      HostFake::Now += 500;
    }
    if (clearedAt == 0 && index > 5 && !RealEStopManager::IsEStopped()) {
      clearedAt = HostFake::Now;
    }
  }
  );
  TEST_ASSERT_TRUE(clearedAt >= releasedAt + 500 + (kDebounce - 1) * kSampleMs);
}

TEST_CASE("EStopManager publishes a latch whose event was lost once a task runs", "[device_control][estop][manager]")
{
  resetEStop();
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopEnabled(false));

  HostFake::FailEventPost = true;
  RealEStopManager::SoftwareTrigger();
  TEST_ASSERT_TRUE(RealEStopManager::IsEStopped());
  TEST_ASSERT_TRUE(HostFake::EStopEvents.empty());

  HostFake::FailEventPost = false;
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopEnabled(true));
  sampleRuns({
    {1, 3}
  });
  TEST_ASSERT_TRUE(RealEStopManager::IsEStopped());
  TEST_ASSERT_EQUAL(1, HostFake::EStopEvents.size());
  TEST_ASSERT_TRUE(HostFake::EStopEvents[0] == EStopState::Active);
}

TEST_CASE("EStopManager changes nothing when saving fails", "[device_control][estop][manager]")
{
  resetEStop();
  TaskHandle_t task = estopTask();

  HostFake::FailEStopSave = true;
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopEnabled(false));
  TEST_ASSERT_TRUE(estopTask() == task);

  // Twice: the retry must not mistake the pin for already changed
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopPin(kOtherPin));
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopPin(kOtherPin));
  TEST_ASSERT_TRUE(estopTask() == task);
  TEST_ASSERT_TRUE(contains(HostFake::ReleasedPins, kOtherPin));
  TEST_ASSERT_FALSE(contains(HostFake::ReleasedPins, kPin));

  TEST_ASSERT_FALSE(RealEStopManager::SetEStopLatching(false));
  TEST_ASSERT_TRUE(estopTask() == task);
  HostFake::FailEStopSave = false;

  TEST_ASSERT_TRUE(HostFake::EStopCfg.enabled);
  TEST_ASSERT_TRUE(HostFake::EStopCfg.latching);
  TEST_ASSERT_EQUAL(kPin, HostFake::EStopCfg.gpioPin);

  // And the retry saves and applies it
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopPin(kOtherPin));
  TEST_ASSERT_EQUAL(kOtherPin, HostFake::EStopCfg.gpioPin);
  TEST_ASSERT_TRUE(contains(HostFake::ReleasedPins, kPin));
  TEST_ASSERT_NOT_NULL(estopTask());
}

TEST_CASE("EStopManager latches and keeps the old pin when its task can't restart", "[device_control][estop][manager]")
{
  resetEStop();

  HostFake::FailTaskCreate = true;
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopPin(kOtherPin));
  HostFake::FailTaskCreate = false;

  TEST_ASSERT_TRUE(RealEStopManager::IsEStopped());
  TEST_ASSERT_EQUAL(kPin, HostFake::EStopCfg.gpioPin);
  TEST_ASSERT_FALSE(contains(HostFake::ReleasedPins, kPin));
}

TEST_CASE("EStopManager stays enabled when it is triggered while being disabled", "[device_control][estop][manager]")
{
  resetEStop();

  // Pressed after the setter checked that the E-Stop is clear, before it stops the task
  HostFake::OnConfigSave = [] {
    HostFake::OnConfigSave = nullptr;
    sampleRuns({
      {0, 1}
    });
  };
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopEnabled(false));
  TEST_ASSERT_TRUE(RealEStopManager::IsEStopped());
  TEST_ASSERT_TRUE(HostFake::EStopCfg.enabled);
  TEST_ASSERT_NOT_NULL(estopTask());
}

TEST_CASE("EStopManager refuses the RF, LED and pull-up-less pins", "[device_control][estop][manager]")
{
  resetEStop();
  TaskHandle_t task = estopTask();

  // Board::Get() is read-only to everyone but Board::Init(); the object behind it is not const
  auto& board         = const_cast<BoardDescriptor&>(Board::Get());
  const int8_t oldLed = board.ledGpio;
  board.ledGpio       = kLedPin;

  bool refused = true;
  for (gpio_num_t pin : {CommandHandler::GetRfTxPin(), kLedPin, static_cast<gpio_num_t>(34), GPIO_NUM_NC}) {
    refused = refused && !RealEStopManager::SetEStopPin(pin);
  }
  const auto rfOnLed = CommandHandler::SetRfTxPin(kLedPin);
  board.ledGpio      = oldLed;

  TEST_ASSERT_TRUE(refused);
  TEST_ASSERT_EQUAL(SetGPIOResultCode::PinInUse, rfOnLed);
  TEST_ASSERT_EQUAL(kPin, HostFake::EStopCfg.gpioPin);
  TEST_ASSERT_TRUE(HostFake::ConfiguredPins.empty());  // The RF output was never touched
  TEST_ASSERT_TRUE(estopTask() == task);

  // And the other way around
  TEST_ASSERT_EQUAL(SetGPIOResultCode::PinInUse, CommandHandler::SetRfTxPin(kPin));
}

TEST_CASE("RF and E-Stop pin changes hold the same lock while saving", "[device_control][estop][manager]")
{
  resetEStop();

  int saves  = 0;
  int locked = 0;

  HostFake::OnConfigSave = [&] {
    ++saves;
    ScopedTryLock lock(&PinOwnership::Lock(), 0);
    locked += lock.isLocked() ? 0 : 1;
  };
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopPin(kOtherPin));
  TEST_ASSERT_EQUAL(SetGPIOResultCode::Success, CommandHandler::SetRfTxPin(static_cast<gpio_num_t>(25)));
  TEST_ASSERT_EQUAL(SetGPIOResultCode::Success, CommandHandler::SetRfTxPin(kRfPin));
  HostFake::OnConfigSave = nullptr;

  TEST_ASSERT_EQUAL(3, saves);
  TEST_ASSERT_EQUAL(3, locked);
}

TEST_CASE("RF protects live and pending E-Stop assignments and rejects truncated GPIO numbers", "[device_control][pins]")
{
  resetEStop();
  HostFake::EStopCfg.gpioPin = kOtherPin;
  TEST_ASSERT_EQUAL(SetGPIOResultCode::PinInUse, CommandHandler::SetRfTxPin(kPin));
  TEST_ASSERT_EQUAL(SetGPIOResultCode::PinInUse, CommandHandler::SetRfTxPin(kOtherPin));
  TEST_ASSERT_EQUAL(SetGPIOResultCode::InvalidPin, CommandHandler::SetRfTxPin(static_cast<gpio_num_t>(260)));
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopPin(static_cast<gpio_num_t>(270)));
  TEST_ASSERT_TRUE(HostFake::ConfiguredPins.empty());
}

TEST_CASE("Advertised choices exclude both owners' reservations and keep the caller's own pins", "[device_control][pins]")
{
  using namespace PinOwnership;
  const Snapshot pins {kRfPin, kPin, kLedPin, kOtherPin};
  const auto inputs  = pins.AvailablePins(Role::EStop);
  const auto outputs = pins.AvailablePins(Role::RfTx);
  auto has           = [](const auto& list, int pin) {
    return std::find(list.begin(), list.end(), pin) != list.end();
  };
  TEST_ASSERT_FALSE(has(inputs, kRfPin));
  TEST_ASSERT_FALSE(has(inputs, kLedPin));
  TEST_ASSERT_FALSE(has(inputs, 34));
  TEST_ASSERT_TRUE(has(inputs, kPin));
  TEST_ASSERT_FALSE(has(outputs, kPin));
  TEST_ASSERT_FALSE(has(outputs, kOtherPin));
  TEST_ASSERT_TRUE(has(outputs, kRfPin));
}

TEST_CASE("Boot prioritizes the safety input over saved RF but never takes a live output", "[device_control][pins]")
{
  using namespace PinOwnership;
  Snapshot pins {kPin, kPin, GPIO_NUM_NC, GPIO_NUM_NC};
  TEST_ASSERT_EQUAL(Status::Available, pins.CheckEStopAtBoot());
  TEST_ASSERT_EQUAL(Status::EStop, pins.Check(Role::RfTx, kPin));
  pins.liveRf = kPin;
  TEST_ASSERT_EQUAL(Status::RfTx, pins.CheckEStopAtBoot());
}

TEST_CASE("Fixed LED assignments cannot drive another owner's wiring", "[device_control][pins]")
{
  using namespace PinOwnership;
  auto& board       = const_cast<BoardDescriptor&>(Board::Get());
  const auto oldRgb = board.ws2812bGpio;
  board.ws2812bGpio = kLedPin;
  Snapshot pins {kRfPin, kLedPin, GPIO_NUM_NC, GPIO_NUM_NC};
  const auto conflict  = pins.Check(Role::RgbLed, kLedPin);
  const auto stop      = pins.CheckEStopAtBoot();
  pins.savedEStop      = kPin;
  const auto available = pins.Check(Role::RgbLed, kLedPin);
  const auto rf        = pins.Check(Role::RfTx, kLedPin);
  board.ws2812bGpio    = oldRgb;
  TEST_ASSERT_EQUAL(Status::EStop, conflict);
  TEST_ASSERT_EQUAL(Status::RgbLed, stop);
  TEST_ASSERT_EQUAL(Status::Available, available);
  TEST_ASSERT_EQUAL(Status::RgbLed, rf);
}

TEST_CASE("E-Stop pressed during a pin save keeps the original input", "[device_control][estop][manager]")
{
  resetEStop();
  HostFake::OnConfigSave = [] {
    HostFake::OnConfigSave = nullptr;
    sampleRuns({
      {0, 1}
    });
  };
  auto moved = RealEStopManager::SetEStopPin(kOtherPin);
  TEST_ASSERT_TRUE(RealEStopManager::IsEStopped());
  TEST_ASSERT_FALSE(moved);
  TEST_ASSERT_EQUAL(kPin, HostFake::EStopCfg.gpioPin);
  TEST_ASSERT_NOT_NULL(estopTask());
  TEST_ASSERT_TRUE(contains(HostFake::ReleasedPins, kOtherPin));
  TEST_ASSERT_FALSE(contains(HostFake::ReleasedPins, kPin));
  TEST_ASSERT_EQUAL(kPin, PinOwnership::Read().liveEStop);
}

TEST_CASE("A trip cleared during a pin save still cancels the move", "[device_control][estop][manager]")
{
  resetEStop();
  HostFake::OnConfigSave = [] {
    HostFake::OnConfigSave = nullptr;
    sampleRuns({
      {0,             1},
      {1, kDebounce + 1}
    });
  };
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopPin(kOtherPin));
  TEST_ASSERT_FALSE(RealEStopManager::IsEStopped());
  TEST_ASSERT_EQUAL(kPin, HostFake::EStopCfg.gpioPin);
  TEST_ASSERT_EQUAL(kPin, PinOwnership::Read().liveEStop);
}
