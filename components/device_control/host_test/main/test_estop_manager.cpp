// The real EStopManager: its sampling task, its events and the settings it applies and saves. It is a process-wide
// singleton, so every test starts from resetEStop(): running on kEStopPin, not active, everything saved and published.
#include "real_estop_manager.h"

#include "unity.h"

#include "CommandHandler.h"
#include "estop/EStopStateMachine.h"
#include "host_fakes.h"
#include "openshock_board.h"

#include <cstdint>
#include <vector>

using namespace OpenShock;

namespace {
  const gpio_num_t kEStopPin = static_cast<gpio_num_t>(32);
  const gpio_num_t kOtherPin = static_cast<gpio_num_t>(33);
  const gpio_num_t kRfPin    = static_cast<gpio_num_t>(4);
  const int kPressed         = 0;
  const int kReleased        = 1;
  const int kTickMs          = CONFIG_OPENSHOCK_ESTOP_POLL_INTERVAL_MS;
  const int kDebounceTicks   = EStopStateMachine::kCheckCount;
  const int kHoldTicks       = EStopStateMachine::kHoldToClearTime / kTickMs + 1;
}  // namespace

static TaskHandle_t estopTask()
{
  return HostFake::FindTask("EStopManager");
}

// Samples `ticks` times
static void runTicks(int ticks)
{
  TaskHandle_t task = estopTask();
  TEST_ASSERT_NOT_NULL(task);
  TEST_ASSERT_FALSE(HostFake::RunTask(task, ticks));
}

static bool onlyInputPin(gpio_num_t pin)
{
  return HostFake::InputPins == std::vector<gpio_num_t> {pin};
}

// Runs the button through hold-to-clear in a single run of the task, which starts over with every run
static void clearEStop()
{
  int tick         = 0;
  HostFake::OnTick = [&] {
    HostFake::GpioLevel = (tick >= kDebounceTicks && tick < kDebounceTicks + kHoldTicks) ? kPressed : kReleased;
    tick++;
  };
  runTicks(kDebounceTicks + kHoldTicks + 2 * kDebounceTicks);
  HostFake::OnTick = nullptr;
  TEST_ASSERT_FALSE(RealEStopManager::IsEStopped());
}

static void resetEStop()
{
  HostFake::Reset();
  HostFake::RfConfig = {.txPin = kRfPin, .keepAliveEnabled = false};
  HostFake::EStopCfg = {.enabled = true, .gpioPin = kEStopPin};

  static bool initialized = false;
  if (!initialized) {
    TEST_ASSERT_TRUE(RealEStopManager::Init());
    initialized = true;
  }

  TEST_ASSERT_TRUE(RealEStopManager::SetEStopEnabled(true));
  if (RealEStopManager::IsEStopped()) {
    clearEStop();
  }
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopPin(kEStopPin));
  runTicks(1);
  HostFake::EStopEvents.clear();
  TEST_ASSERT_TRUE(onlyInputPin(kEStopPin));
}

TEST_CASE("EStopManager keeps sampling on time while the event queue is full", "[device_control][estop]")
{
  resetEStop();

  // Trip and clear with the queue full, then press again: it must register on the very next sample
  HostFake::FailEventPost = true;
  const int clearAt       = 1 + kDebounceTicks + kHoldTicks + kDebounceTicks;
  const int pressAgainAt  = clearAt + EStopStateMachine::kRearmGraceTime / kTickMs + 5;
  const int64_t start     = HostFake::Now;
  int tick                = 0;
  bool wasClear           = false;
  bool trippedAgain       = false;
  HostFake::OnTick        = [&] {
    if (tick == pressAgainAt) {
      wasClear = !RealEStopManager::IsEStopped();
    }
    if (tick == pressAgainAt + 1) {
      trippedAgain            = RealEStopManager::IsEStopped();
      HostFake::FailEventPost = false;
    }
    bool pressed        = tick == 0 || (tick > kDebounceTicks && tick <= kDebounceTicks + kHoldTicks) || tick >= pressAgainAt;
    HostFake::GpioLevel = pressed ? kPressed : kReleased;
    tick++;
  };
  runTicks(pressAgainAt + 3);

  TEST_ASSERT_TRUE(wasClear);
  TEST_ASSERT_TRUE(trippedAgain);
  TEST_ASSERT_EQUAL_INT64(start + (pressAgainAt + 3) * kTickMs, HostFake::Now);  // No post cost any time

  // Listeners hear about the state once the queue has room, and only once
  TEST_ASSERT_EQUAL(1, HostFake::EStopEvents.size());
  TEST_ASSERT_TRUE(HostFake::EStopEvents[0] == EStopState::Active);
}

TEST_CASE("EStopManager doesn't catch up on missed samples", "[device_control][estop]")
{
  resetEStop();

  // The task is held up for 100 ms. The samples after that must be a full interval apart again, not back to back.
  int tick         = 0;
  int tooClose     = 0;
  int64_t last     = HostFake::Now - kTickMs;
  HostFake::OnTick = [&] {
    if (HostFake::Now - last < kTickMs) {
      tooClose++;
    }
    last = HostFake::Now;
    if (tick == 3) {
      HostFake::Now += 100;
    }
    tick++;
  };
  runTicks(20);
  TEST_ASSERT_EQUAL(20, tick);
  TEST_ASSERT_EQUAL(0, tooClose);
}

TEST_CASE("EStopManager stays on when disabling it can't be saved", "[device_control][estop]")
{
  resetEStop();

  HostFake::FailConfigSave = true;
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopEnabled(false));
  TEST_ASSERT_NOT_NULL(estopTask());
  TEST_ASSERT_TRUE(HostFake::EStopCfg.enabled);

  HostFake::FailConfigSave = false;
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopEnabled(false));
  TEST_ASSERT_NULL(estopTask());
  TEST_ASSERT_FALSE(HostFake::EStopCfg.enabled);

  HostFake::FailConfigSave = true;
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopEnabled(true));
  TEST_ASSERT_NULL(estopTask());
}

TEST_CASE("EStopManager keeps the old pin when the new one can't be saved", "[device_control][estop]")
{
  resetEStop();

  HostFake::FailConfigSave = true;
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopPin(kOtherPin));
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopPin(kOtherPin));  // A retry isn't mistaken for "no change"
  TEST_ASSERT_EQUAL(kEStopPin, HostFake::EStopCfg.gpioPin);
  TEST_ASSERT_TRUE(onlyInputPin(kEStopPin));
  TEST_ASSERT_NOT_NULL(estopTask());
  TEST_ASSERT_FALSE(RealEStopManager::SetEStopPin(kEStopPin));  // Nor is the current pin reported as saved

  HostFake::FailConfigSave = false;
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopPin(kOtherPin));
  TEST_ASSERT_EQUAL(kOtherPin, HostFake::EStopCfg.gpioPin);
  TEST_ASSERT_TRUE(onlyInputPin(kOtherPin));
  TEST_ASSERT_NOT_NULL(estopTask());
}

TEST_CASE("EStopManager refuses pins that are taken or can't be pulled up", "[device_control][estop]")
{
  resetEStop();

  for (int pin : {static_cast<int>(kRfPin), OPENSHOCK_LED_GPIO, OPENSHOCK_LED_WS2812B, 34, 39, 99, -1}) {
    TEST_ASSERT_FALSE(RealEStopManager::SetEStopPin(static_cast<gpio_num_t>(pin)));
  }

  TEST_ASSERT_EQUAL(kEStopPin, HostFake::EStopCfg.gpioPin);
  TEST_ASSERT_TRUE(onlyInputPin(kEStopPin));  // GPIO modes are untouched
  TEST_ASSERT_EQUAL(kRfPin, HostFake::RfConfig.txPin);
}

TEST_CASE("EStopManager publishes a trigger without a task once the event queue has room", "[device_control][estop]")
{
  resetEStop();
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopEnabled(false));

  HostFake::FailEventPost = true;
  RealEStopManager::SoftwareTrigger();
  TEST_ASSERT_TRUE(RealEStopManager::IsEStopped());
  TEST_ASSERT_TRUE(HostFake::FireTimer());  // Still full
  TEST_ASSERT_TRUE(HostFake::EStopEvents.empty());

  HostFake::FailEventPost = false;
  TEST_ASSERT_TRUE(HostFake::FireTimer());
  TEST_ASSERT_EQUAL(1, HostFake::EStopEvents.size());
  TEST_ASSERT_TRUE(HostFake::EStopEvents[0] == EStopState::Active);
  TEST_ASSERT_FALSE(HostFake::FireTimer());
}

TEST_CASE("EStopManager task publishes a state left unpublished before it started", "[device_control][estop]")
{
  resetEStop();
  TEST_ASSERT_TRUE(RealEStopManager::SetEStopEnabled(false));

  HostFake::FailEventPost = true;
  RealEStopManager::SoftwareTrigger();
  HostFake::FailEventPost = false;

  TEST_ASSERT_TRUE(RealEStopManager::SetEStopEnabled(true));
  runTicks(3);
  TEST_ASSERT_EQUAL(1, HostFake::EStopEvents.size());
  TEST_ASSERT_TRUE(HostFake::EStopEvents[0] == EStopState::Active);
  TEST_ASSERT_TRUE(RealEStopManager::IsEStopped());

  HostFake::FireTimer();  // The retry finds nothing left to do
  TEST_ASSERT_EQUAL(1, HostFake::EStopEvents.size());
}
