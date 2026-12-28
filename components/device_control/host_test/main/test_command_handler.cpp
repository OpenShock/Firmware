// CommandHandler, the producer half of the e-stop interlock, and the keep-alive task
// it manages. CommandHandler is a process-wide singleton, so every test starts from
// resetCommandHandler(): one Init(), then a fresh transmitter and keep-alive off.
#include "unity.h"

#include "CommandHandler.h"
#include "frames.h"
#include "host_fakes.h"

#include <cstdint>

using namespace OpenShock;

namespace {
  const gpio_num_t kTxPin       = static_cast<gpio_num_t>(4);
  const ShockerModelType kModel = ShockerModelType::Petrainer;
  const uint16_t kShockerId     = 777;
  const int kBudget             = 10'000;
  const int64_t kKeepAliveMs    = 60'000;
}  // namespace

static void resetCommandHandler()
{
  HostFake::Reset();

  static bool initialized = false;
  if (!initialized) {
    // Init only runs once, so its pin conflict handling is checked here: RF stays off and the setting is kept
    HostFake::RfConfig = {.txPin = static_cast<gpio_num_t>(13), .keepAliveEnabled = false};
    HostFake::EStopCfg = {.enabled = false, .gpioPin = static_cast<gpio_num_t>(13)};
    TEST_ASSERT_TRUE(CommandHandler::Init());
    TEST_ASSERT_FALSE(CommandHandler::Ok());
    TEST_ASSERT_EQUAL(13, HostFake::RfConfig.txPin);
    TEST_ASSERT_EQUAL(SetGPIOResultCode::PinInUse, CommandHandler::SetRfTxPin(static_cast<gpio_num_t>(13)));
    HostFake::EStopCfg = {.enabled = false, .gpioPin = GPIO_NUM_NC};
    initialized        = true;
  }

  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(false));
  TEST_ASSERT_EQUAL(SetGPIOResultCode::Success, CommandHandler::SetRfTxPin(kTxPin));
  TEST_ASSERT_TRUE(CommandHandler::Ok());
}

TEST_CASE("RF skew only changes after a successful save", "[device_control][command]")
{
  resetCommandHandler();
  TEST_ASSERT_TRUE(CommandHandler::SetRfSkewUs(50));
  HostFake::FailSkewSave = true;
  TEST_ASSERT_FALSE(CommandHandler::SetRfSkewUs(-25));
  TEST_ASSERT_EQUAL_INT(50, CommandHandler::GetRfSkewUs());
  TEST_ASSERT_EQUAL_INT(50, HostFake::RfConfig.skewUs);
  HostFake::FailSkewSave = false;
  TEST_ASSERT_TRUE(CommandHandler::SetRfSkewUs(0));
}

static TaskHandle_t transmitTask()
{
  TaskHandle_t task = HostFake::FindTask("RFTx-4");
  TEST_ASSERT_NOT_NULL(task);
  return task;
}

// Steps the keep-alive task until the fake clock passes `until`. Returns whether it handed anything to the transmitter.
static bool runKeepAliveUntil(TaskHandle_t keepAlive, QueueHandle_t rfQueue, int64_t until)
{
  bool pinged      = false;
  HostFake::OnIdle = [&] {
    if (HostFake::QueueLength(rfQueue) > 0) {
      pinged = true;
      throw HostFake::TaskBlocked {};
    }
    if (HostFake::Now > until) {
      throw HostFake::TaskBlocked {};
    }
  };
  HostFake::RunTask(keepAlive, kBudget);
  HostFake::OnIdle = nullptr;
  return pinged;
}

TEST_CASE("CommandHandler transmits commands while not e-stopped", "[device_control][command]")
{
  resetCommandHandler();

  auto shock = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 25);

  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Shock, 25, 300));
  HostFake::RunTask(transmitTask(), kBudget);

  TEST_ASSERT_TRUE(TestFrames::Count(shock) > 0);
}

TEST_CASE("CommandHandler reports activity at most once a minute", "[device_control][command]")
{
  resetCommandHandler();
  HostFake::Now += 60'000;  // Clear of whatever an earlier test reported

  // The activity event keeps WiFiManager's radio out of power save; one per command would flood the event loop.
  for (int i = 0; i < 3; i++) {
    TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 300));
  }
  TEST_ASSERT_EQUAL(1, HostFake::ActivityPosts);

  HostFake::Now += 59'999;
  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 300));
  TEST_ASSERT_EQUAL(1, HostFake::ActivityPosts);

  HostFake::Now += 1;
  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 300));
  TEST_ASSERT_EQUAL(2, HostFake::ActivityPosts);

  HostFake::RunTask(transmitTask(), kBudget);  // Send what was queued so the next test starts with an empty queue
}

TEST_CASE("CommandHandler posts no activity when the transmit queue rejects a command", "[device_control][command]")
{
  resetCommandHandler();
  HostFake::Now += 60'000;  // Clear the throttle window left by earlier tests

  // Fill the transmit queue until a command is rejected
  int accepted = 0;
  while (CommandHandler::HandleCommand(kModel, kShockerId + accepted, ShockerCommandType::Vibrate, 10, 300)) {
    accepted++;
  }
  TEST_ASSERT_GREATER_THAN(0, accepted);

  // Past the throttle window, so an unconditional post would not be suppressed
  HostFake::Now += 60'000;
  const int postsBefore = HostFake::ActivityPosts;
  TEST_ASSERT_FALSE(CommandHandler::HandleCommand(kModel, kShockerId + accepted, ShockerCommandType::Vibrate, 10, 300));
  TEST_ASSERT_EQUAL(postsBefore, HostFake::ActivityPosts);

  HostFake::RunTask(transmitTask(), kBudget);  // Drain the queue for the next test
}

TEST_CASE("CommandHandler reports activity again after a failed event post", "[device_control][command]")
{
  resetCommandHandler();
  HostFake::Now += 60'000;  // Clear the throttle window left by earlier tests

  HostFake::FailEventPost = true;
  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 300));
  TEST_ASSERT_EQUAL(0, HostFake::ActivityPosts);

  // The failed post did not start the throttle window: the next command posts right away
  HostFake::FailEventPost = false;
  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 300));
  TEST_ASSERT_EQUAL(1, HostFake::ActivityPosts);

  HostFake::RunTask(transmitTask(), kBudget);
}

TEST_CASE("CommandHandler refuses commands while e-stopped", "[device_control][command][estop]")
{
  resetCommandHandler();

  HostFake::EStopped = true;
  TEST_ASSERT_FALSE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Shock, 100, 1000));
  TEST_ASSERT_FALSE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 100, 1000));
  TEST_ASSERT_FALSE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Sound, 0, 1000));
  TEST_ASSERT_EQUAL(0, HostFake::ActivityPosts);  // Refused commands are not activity

  // Nothing even reached the transmitter's queue.
  HostFake::EStopped = false;
  HostFake::RunTask(transmitTask(), kBudget);
  TEST_ASSERT_EQUAL(0, HostFake::Transmissions.size());
}

TEST_CASE("CommandHandler command accepted just before an e-stop is still dropped by the transmitter", "[device_control][command][estop]")
{
  // Producer passes the check, then the e-stop trips before the RF task dequeues
  // it: the consumer-side check must catch it.
  resetCommandHandler();

  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Shock, 100, 1000));
  HostFake::EStopped = true;

  HostFake::RunTask(transmitTask(), kBudget);
  TEST_ASSERT_EQUAL(0, HostFake::Transmissions.size());
}

TEST_CASE("CommandHandler zero-duration commands only send terminators", "[device_control][command]")
{
  resetCommandHandler();

  auto shock = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 100);

  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Shock, 100, 0));
  HostFake::RunTask(transmitTask(), kBudget);

  TEST_ASSERT_EQUAL(0, TestFrames::Count(shock));
  TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Terminator(kModel, kShockerId)) > 0);
  TEST_ASSERT_EQUAL(HostFake::Transmissions.size(), TestFrames::Count(TestFrames::Terminator(kModel, kShockerId)));
}

TEST_CASE("CommandHandler never transmits an unknown shocker model", "[device_control][command]")
{
  resetCommandHandler();

  // HandleCommand does not validate the model (the encoder lookup in the RF task
  // rejects it), so only assert nothing goes on air.
  CommandHandler::HandleCommand(static_cast<ShockerModelType>(200), kShockerId, ShockerCommandType::Shock, 100, 1000);
  HostFake::RunTask(transmitTask(), kBudget);

  TEST_ASSERT_EQUAL(0, HostFake::Transmissions.size());
}

TEST_CASE("CommandHandler refuses commands without a transmitter", "[device_control][command]")
{
  resetCommandHandler();

  // A pin the (ESP32) chipset accepts, so the RMT channel failure is what is hit.
  HostFake::FailRmtChannel = true;
  TEST_ASSERT_EQUAL(SetGPIOResultCode::InternalError, CommandHandler::SetRfTxPin(static_cast<gpio_num_t>(13)));
  HostFake::FailRmtChannel = false;

  TEST_ASSERT_FALSE(CommandHandler::Ok());
  TEST_ASSERT_FALSE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Shock, 10, 100));
}

TEST_CASE("CommandHandler invalid TX pin keeps the current transmitter", "[device_control][command]")
{
  resetCommandHandler();

  TEST_ASSERT_EQUAL(SetGPIOResultCode::InvalidPin, CommandHandler::SetRfTxPin(static_cast<gpio_num_t>(99)));
  TEST_ASSERT_EQUAL(SetGPIOResultCode::InvalidPin, CommandHandler::SetRfTxPin(GPIO_NUM_NC));

  TEST_ASSERT_TRUE(CommandHandler::Ok());
  TEST_ASSERT_EQUAL(kTxPin, CommandHandler::GetRfTxPin());
  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 100));
}

TEST_CASE("CommandHandler refuses the E-Stop pin as TX pin and keeps the current transmitter", "[device_control][command][estop]")
{
  resetCommandHandler();

  // Configured but disabled still counts: enabling the E-Stop later must not find its pin driven by RF.
  const gpio_num_t estopPin = static_cast<gpio_num_t>(13);
  HostFake::EStopCfg        = {.enabled = false, .gpioPin = estopPin};

  TEST_ASSERT_EQUAL(SetGPIOResultCode::PinInUse, CommandHandler::SetRfTxPin(estopPin));

  TEST_ASSERT_TRUE(CommandHandler::Ok());
  TEST_ASSERT_EQUAL(kTxPin, CommandHandler::GetRfTxPin());
}

TEST_CASE("CommandHandler keep-alive enable/disable starts and stops its task", "[device_control][command][keepalive]")
{
  resetCommandHandler();
  size_t queuesBefore = HostFake::LiveQueueCount();
  TEST_ASSERT_NULL(HostFake::FindTask("KeepAliveTask"));

  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(true));
  TEST_ASSERT_TRUE(HostFake::RfConfig.keepAliveEnabled);
  TaskHandle_t keepAlive = HostFake::FindTask("KeepAliveTask");
  TEST_ASSERT_NOT_NULL(keepAlive);
  TEST_ASSERT_EQUAL(queuesBefore + 1, HostFake::LiveQueueCount());

  // Enabling twice does not start a second task.
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(true));
  TEST_ASSERT_TRUE(HostFake::FindTask("KeepAliveTask") == keepAlive);

  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(false));
  TEST_ASSERT_FALSE(HostFake::RfConfig.keepAliveEnabled);
  TEST_ASSERT_TRUE(HostFake::TaskStopped(keepAlive));
  TEST_ASSERT_NULL(HostFake::FindTask("KeepAliveTask"));
  TEST_ASSERT_EQUAL(queuesBefore, HostFake::LiveQueueCount());

  // With keep-alive off, commands still work and nothing is queued for it.
  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 100));
  TEST_ASSERT_EQUAL(queuesBefore, HostFake::LiveQueueCount());
}

TEST_CASE("PET998DR never registers for zero-level keep-alives", "[device_control][command]")
{
  resetCommandHandler();
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(true));
  auto queue = HostFake::NewestQueue();
  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(ShockerModelType::Petrainer998DR, kShockerId, ShockerCommandType::Vibrate, 10, 100));
  TEST_ASSERT_EQUAL(0, HostFake::QueueLength(queue));
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(false));
}

TEST_CASE("CommandHandler only feeds keep-alive for accepted commands", "[device_control][command][keepalive][estop]")
{
  resetCommandHandler();
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(true));
  QueueHandle_t keepAliveQueue = HostFake::NewestQueue();

  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 100));
  TEST_ASSERT_EQUAL(1, HostFake::QueueLength(keepAliveQueue));

  HostFake::EStopped = true;
  TEST_ASSERT_FALSE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 100));
  TEST_ASSERT_EQUAL(1, HostFake::QueueLength(keepAliveQueue));

  HostFake::EStopped = false;
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(false));
}

TEST_CASE("CommandHandler keep-alive pings a shocker after a minute of inactivity", "[device_control][command][keepalive]")
{
  resetCommandHandler();
  QueueHandle_t rfQueue = HostFake::NewestQueue();
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(true));
  QueueHandle_t keepAliveQueue = HostFake::NewestQueue();
  TaskHandle_t keepAlive       = HostFake::FindTask("KeepAliveTask");

  int64_t commandEnd = HostFake::Now + 500;
  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 500));
  TEST_ASSERT_EQUAL(1, HostFake::QueueLength(keepAliveQueue));

  // Play the command out so the transmitter's queue is empty again.
  HostFake::RunTask(transmitTask(), kBudget);
  TEST_ASSERT_EQUAL(0, HostFake::QueueLength(rfQueue));
  HostFake::Transmissions.clear();

  // Step the keep-alive task until it hands something to the transmitter.
  int64_t pingedAt = 0;
  HostFake::OnIdle = [&] {
    if (HostFake::QueueLength(rfQueue) > 0) {
      pingedAt = HostFake::Now;
      throw HostFake::TaskBlocked {};
    }
  };
  HostFake::RunTask(keepAlive, kBudget);
  HostFake::OnIdle = nullptr;

  TEST_ASSERT_NOT_EQUAL(0, pingedAt);
  TEST_ASSERT_TRUE(pingedAt > commandEnd + kKeepAliveMs);
  TEST_ASSERT_TRUE(pingedAt <= commandEnd + kKeepAliveMs + 10);
  TEST_ASSERT_EQUAL(1, HostFake::QueueLength(rfQueue));

  // The ping is a silent 0-intensity vibrate.
  auto ping = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Vibrate, 0);
  HostFake::RunTask(transmitTask(), kBudget);
  TEST_ASSERT_FALSE(HostFake::Transmissions.empty());
  TEST_ASSERT_EQUAL(HostFake::Transmissions.size(), TestFrames::Count(ping));

  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(false));
}

TEST_CASE("CommandHandler keep-alive tracks at most 16 shockers, dropping the least recently used", "[device_control][command][keepalive]")
{
  resetCommandHandler();
  QueueHandle_t rfQueue = HostFake::NewestQueue();
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(true));
  TaskHandle_t keepAlive = HostFake::FindTask("KeepAliveTask");

  // Shockers 1..17, each a little later than the one before, so shocker 1 is the least recently used
  for (uint16_t id = 1; id <= 17; id++) {
    TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, id, ShockerCommandType::Vibrate, 10, 100));
    HostFake::RunTask(transmitTask(), kBudget);
    HostFake::Now += 10;
  }
  TEST_ASSERT_EQUAL(0, HostFake::QueueLength(rfQueue));
  HostFake::Transmissions.clear();

  // The shockers fall due 10 ms apart, so run past the last deadline (but not into the next interval) rather than
  // stopping at the first ping
  int64_t until    = HostFake::Now + kKeepAliveMs + 1000;
  HostFake::OnIdle = [&] {
    if (HostFake::Now > until) {
      throw HostFake::TaskBlocked {};
    }
  };
  HostFake::RunTask(keepAlive, kBudget);
  HostFake::OnIdle = nullptr;
  TEST_ASSERT_EQUAL(16, HostFake::QueueLength(rfQueue));

  HostFake::RunTask(transmitTask(), kBudget);
  TEST_ASSERT_EQUAL(0, TestFrames::Count(TestFrames::Payload(kModel, 1, ShockerCommandType::Vibrate, 0)));
  TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Payload(kModel, 2, ShockerCommandType::Vibrate, 0)) > 0);
  TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Payload(kModel, 17, ShockerCommandType::Vibrate, 0)) > 0);

  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(false));
}

TEST_CASE("CommandHandler keep-alive stays up but sends nothing while e-stopped", "[device_control][command][keepalive][estop]")
{
  resetCommandHandler();
  QueueHandle_t rfQueue = HostFake::NewestQueue();
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(true));
  TaskHandle_t keepAlive = HostFake::FindTask("KeepAliveTask");
  TEST_ASSERT_NOT_NULL(keepAlive);

  int64_t commandEnd = HostFake::Now + 500;
  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 500));
  HostFake::RunTask(transmitTask(), kBudget);
  TEST_ASSERT_EQUAL(0, HostFake::QueueLength(rfQueue));

  // Well past the keep-alive interval, nothing goes out and the task is still there.
  HostFake::EStopped = true;
  TEST_ASSERT_FALSE(runKeepAliveUntil(keepAlive, rfQueue, commandEnd + 2 * kKeepAliveMs));
  TEST_ASSERT_FALSE(HostFake::TaskStopped(keepAlive));

  // Shockers seen before the e-stop were forgotten, so clearing it doesn't bring their pings back.
  HostFake::EStopped = false;
  TEST_ASSERT_FALSE(runKeepAliveUntil(keepAlive, rfQueue, HostFake::Now + 2 * kKeepAliveMs));

  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(false));
}

TEST_CASE("CommandHandler keep-alive enabled while e-stopped starts its task", "[device_control][command][keepalive][estop]")
{
  resetCommandHandler();

  HostFake::EStopped = true;
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(true));
  TEST_ASSERT_TRUE(HostFake::RfConfig.keepAliveEnabled);
  TEST_ASSERT_NOT_NULL(HostFake::FindTask("KeepAliveTask"));

  HostFake::EStopped = false;
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(false));
}

TEST_CASE("Failed pin persistence restores the old transmitter", "[device_control][command]")
{
  resetCommandHandler();
  HostFake::FailPinSave = true;
  TEST_ASSERT_EQUAL(SetGPIOResultCode::InternalError, CommandHandler::SetRfTxPin(static_cast<gpio_num_t>(13)));
  HostFake::FailPinSave = false;
  TEST_ASSERT_TRUE(CommandHandler::Ok());
  TEST_ASSERT_EQUAL(kTxPin, CommandHandler::GetRfTxPin());
  TEST_ASSERT_EQUAL(kTxPin, HostFake::RfConfig.txPin);
}

TEST_CASE("Repeated live pin swaps release the previous transmitter and its queue", "[device_control][command]")
{
  resetCommandHandler();
  const auto queues = HostFake::LiveQueueCount();
  for (int i = 0; i < 10; ++i) {
    TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 200));
    const auto pin = i % 2 == 0 ? static_cast<gpio_num_t>(13) : kTxPin;
    TEST_ASSERT_EQUAL(SetGPIOResultCode::Success, CommandHandler::SetRfTxPin(pin));
    TEST_ASSERT_EQUAL(pin, CommandHandler::GetRfTxPin());
    TEST_ASSERT_EQUAL(pin, HostFake::RfConfig.txPin);
    TEST_ASSERT_EQUAL(queues, HostFake::LiveQueueCount());
    TEST_ASSERT_NULL(HostFake::FindTask(pin == kTxPin ? "RFTx-13" : "RFTx-4"));
  }
}

TEST_CASE("CommandHandler doesn't wait for a full keep-alive queue", "[device_control][command][keepalive]")
{
  resetCommandHandler();
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(true));
  QueueHandle_t keepAliveQueue = HostFake::NewestQueue();

  int64_t start = HostFake::Now;
  for (int i = 0; i < CONFIG_OPENSHOCK_KEEPALIVE_QUEUE_SIZE + 5; i++) {
    HostFake::LastQueueSendTimeout = portMAX_DELAY;
    TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 100));
    TEST_ASSERT_EQUAL(0, HostFake::LastQueueSendTimeout);  // The keep-alive queue is the last one it sends to
  }
  TEST_ASSERT_EQUAL(CONFIG_OPENSHOCK_KEEPALIVE_QUEUE_SIZE, HostFake::QueueLength(keepAliveQueue));
  TEST_ASSERT_EQUAL_INT64(start, HostFake::Now);

  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(false));
  HostFake::RunTask(transmitTask(), kBudget);
}

TEST_CASE("CommandHandler keep-alive forgets shockers after an e-stop it never saw", "[device_control][command][keepalive][estop]")
{
  resetCommandHandler();
  QueueHandle_t rfQueue = HostFake::NewestQueue();
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(true));
  TaskHandle_t keepAlive = HostFake::FindTask("KeepAliveTask");

  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 100));
  HostFake::RunTask(transmitTask(), kBudget);
  HostFake::EStopped = true;
  HostFake::EStopped = false;
  TEST_ASSERT_FALSE(runKeepAliveUntil(keepAlive, rfQueue, HostFake::Now + 2 * kKeepAliveMs));

  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(false));
}

TEST_CASE("CommandHandler keep-alive stays as it was when saving fails", "[device_control][command][keepalive]")
{
  resetCommandHandler();

  HostFake::FailKeepAliveSave = true;
  TEST_ASSERT_FALSE(CommandHandler::SetKeepAliveEnabled(true));
  TEST_ASSERT_NULL(HostFake::FindTask("KeepAliveTask"));
  HostFake::FailKeepAliveSave = false;

  HostFake::FailTaskCreate = true;
  TEST_ASSERT_FALSE(CommandHandler::SetKeepAliveEnabled(true));
  TEST_ASSERT_FALSE(HostFake::RfConfig.keepAliveEnabled);
}

TEST_CASE("CommandHandler keep-alive doesn't cut into a command it was never told about", "[device_control][command][keepalive]")
{
  resetCommandHandler();
  QueueHandle_t rfQueue = HostFake::NewestQueue();
  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(true));
  TaskHandle_t keepAlive = HostFake::FindTask("KeepAliveTask");

  // The first command fills the keep-alive queue, so the one a minute later isn't tracked and a ping falls due during it
  for (int i = 0; i < CONFIG_OPENSHOCK_KEEPALIVE_QUEUE_SIZE; i++) {
    TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 100));
  }
  HostFake::RunTask(transmitTask(), kBudget);
  HostFake::Transmissions.clear();
  HostFake::Now += kKeepAliveMs + 1000;
  const int64_t end = HostFake::Now + 5000;
  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Shock, 25, 5000));

  HostFake::RunTask(keepAlive, 1);
  TEST_ASSERT_EQUAL(2, HostFake::QueueLength(rfQueue));  // The command and the ping
  HostFake::RunTask(transmitTask(), kBudget);

  auto shock = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 25);
  TEST_ASSERT_TRUE(TestFrames::Count(shock) > 0);
  for (const auto& frame : HostFake::Transmissions) {
    TEST_ASSERT_EQUAL(frame.at < end, frame.symbols == shock);
  }

  TEST_ASSERT_TRUE(CommandHandler::SetKeepAliveEnabled(false));
}

TEST_CASE("CommandHandler rejects a stale batch even after the E-Stop clears", "[device_control][command]")
{
  resetCommandHandler();
  const auto before  = HostFake::EStopped.count();
  HostFake::EStopped = true;
  HostFake::EStopped = false;
  TEST_ASSERT_FALSE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 20, 300, before));
  TEST_ASSERT_TRUE(CommandHandler::HandleCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 20, 300, HostFake::EStopped.count()));
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
}
