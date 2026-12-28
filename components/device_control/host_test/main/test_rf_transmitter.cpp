// RFTransmitter::TransmitTask, the consumer half of the e-stop interlock: commands
// that reach its queue while e-stopped must be dropped, and live commands must be cut
// to their terminator frames the moment the e-stop trips.
#include "unity.h"

#include "frames.h"
#include "host_fakes.h"
#include "radio/RFTransmitter.h"

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

using namespace OpenShock;

namespace {
  const gpio_num_t kPin                = static_cast<gpio_num_t>(5);
  const ShockerModelType kModel        = ShockerModelType::CaiXianlin;
  const uint16_t kShockerId            = 4321;
  const int kBudget                    = 10'000;
  const ShockerModelType kUnknownModel = static_cast<ShockerModelType>(200);
}  // namespace

static TaskHandle_t transmitTask()
{
  TaskHandle_t task = HostFake::FindTask("RFTx-5");
  TEST_ASSERT_NOT_NULL(task);
  return task;
}

TEST_CASE("RFTransmitter sends the payload for the duration, then terminators", "[device_control][rf]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);
  TEST_ASSERT_TRUE(tx.ok());

  auto shock      = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 50);
  auto terminator = TestFrames::Terminator(kModel, kShockerId);

  int64_t start = HostFake::Now;
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 50, 200));

  // Returns false: the task finished every sequence and went back to waiting.
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));

  TEST_ASSERT_TRUE(TestFrames::Count(shock) > 0);
  TEST_ASSERT_TRUE(TestFrames::Count(terminator) > 0);
  TEST_ASSERT_EQUAL(HostFake::Transmissions.size(), TestFrames::Count(shock) + TestFrames::Count(terminator));

  for (const auto& frame : HostFake::Transmissions) {
    if (frame.symbols == shock) {
      TEST_ASSERT_TRUE(frame.at < start + 200);
    } else {
      // Terminators follow the payload for the 300 ms terminator window.
      TEST_ASSERT_TRUE(frame.at >= start + 200);
      TEST_ASSERT_TRUE(frame.at < start + 200 + 300);
    }
  }
}

TEST_CASE("RFTransmitter drops commands queued while e-stopped", "[device_control][rf][estop]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  HostFake::EStopped = true;
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 100, 1000));
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 100, 1000));
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId + 1, ShockerCommandType::Sound, 100, 1000));

  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));

  TEST_ASSERT_EQUAL(0, HostFake::Transmissions.size());
}

TEST_CASE("RFTransmitter cuts live commands to terminators when the e-stop trips", "[device_control][rf][estop]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  auto shock      = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 80);
  auto otherShock = TestFrames::Payload(kModel, kShockerId + 1, ShockerCommandType::Shock, 80);
  auto lateCmd    = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Vibrate, 30);
  auto terminator = TestFrames::Terminator(kModel, kShockerId);

  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 80, 10'000));
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId + 1, ShockerCommandType::Shock, 80, 10'000));

  // Trip the e-stop mid-transmission, and have a command race in right behind it.
  size_t trippedAfter  = 0;
  HostFake::OnTransmit = [&] {
    if (!HostFake::EStopped && HostFake::Transmissions.size() == 6) {
      HostFake::EStopped = true;
      trippedAfter       = HostFake::Transmissions.size();
      tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 30, 10'000);
    }
  };

  int64_t start = HostFake::Now;
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_EQUAL(6, trippedAfter);

  for (size_t i = 0; i < HostFake::Transmissions.size(); i++) {
    const auto& symbols = HostFake::Transmissions[i].symbols;
    if (i < trippedAfter) {
      TEST_ASSERT_TRUE(symbols == shock || symbols == otherShock);
    } else {
      TEST_ASSERT_FALSE(symbols == shock);
      TEST_ASSERT_FALSE(symbols == otherShock);
      TEST_ASSERT_FALSE(symbols == lateCmd);
    }
  }

  TEST_ASSERT_TRUE(TestFrames::Count(terminator) > 0);
  TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Terminator(kModel, kShockerId + 1)) > 0);

  // Both 10 s commands were finished off within the terminator window, not their duration.
  TEST_ASSERT_TRUE(HostFake::Transmissions.back().at < start + 1000);
}

TEST_CASE("RFTransmitter stops payloads within the round in which the e-stop trips", "[device_control][rf][estop]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  auto first  = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 70);
  auto second = TestFrames::Payload(kModel, kShockerId + 1, ShockerCommandType::Shock, 70);
  auto third  = TestFrames::Payload(kModel, kShockerId + 2, ShockerCommandType::Shock, 70);

  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 70, 10'000));
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId + 1, ShockerCommandType::Shock, 70, 10'000));
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId + 2, ShockerCommandType::Shock, 70, 10'000));

  // Trip after the first frame of a round (3 sequences per round), not at a round boundary.
  size_t trippedAfter  = 0;
  HostFake::OnTransmit = [&] {
    if (!HostFake::EStopped && HostFake::Transmissions.size() == 7) {
      HostFake::EStopped = true;
      trippedAfter       = HostFake::Transmissions.size();
    }
  };

  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_EQUAL(7, trippedAfter);

  // The rest of that round already sends terminators instead of the remaining payloads.
  for (size_t i = trippedAfter; i < HostFake::Transmissions.size(); i++) {
    const auto& symbols = HostFake::Transmissions[i].symbols;
    TEST_ASSERT_FALSE(symbols == first);
    TEST_ASSERT_FALSE(symbols == second);
    TEST_ASSERT_FALSE(symbols == third);
  }
}

TEST_CASE("RFTransmitter sends every shocker a terminator even when rounds outlast the terminator window", "[device_control][rf]")
{
  HostFake::Reset();
  // 4 sequences x 120 ms per frame = 480 ms per round, longer than the 300 ms terminator window.
  HostFake::RmtFrameMs = 120;
  RFTransmitter tx(kPin);

  for (uint16_t i = 0; i < 4; i++) {
    TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId + i, ShockerCommandType::Vibrate, 10, 100));
  }

  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));

  for (uint16_t i = 0; i < 4; i++) {
    TEST_ASSERT_TRUE_MESSAGE(TestFrames::Count(TestFrames::Terminator(kModel, kShockerId + i)) > 0, "a shocker never got a terminator");
  }
}

TEST_CASE("RFTransmitter resumes once the e-stop clears", "[device_control][rf][estop]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  auto dropped  = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 90);
  auto accepted = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Vibrate, 20);

  HostFake::EStopped = true;
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 90, 1000));

  // Once the task is idle, clear the e-stop and send a fresh command.
  bool cleared     = false;
  HostFake::OnIdle = [&] {
    if (!cleared) {
      cleared            = true;
      HostFake::EStopped = false;
      tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 20, 200);
    }
  };

  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_TRUE(cleared);

  TEST_ASSERT_EQUAL(0, TestFrames::Count(dropped));
  TEST_ASSERT_TRUE(TestFrames::Count(accepted) > 0);
}

TEST_CASE("RFTransmitter Stop replaces a live command with a short zero-intensity vibrate", "[device_control][rf]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  auto shock = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 80);
  auto stop  = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Vibrate, 0);

  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 80, 10'000));

  size_t stoppedAfter  = 0;
  HostFake::OnTransmit = [&] {
    if (stoppedAfter == 0 && HostFake::Transmissions.size() == 3) {
      stoppedAfter = HostFake::Transmissions.size();
      // Intensity/duration are ignored for Stop.
      tx.SendCommand(kModel, kShockerId, ShockerCommandType::Stop, 99, 10'000, false);
    }
  };

  int64_t start = HostFake::Now;
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));

  for (size_t i = stoppedAfter; i < HostFake::Transmissions.size(); i++) {
    TEST_ASSERT_TRUE(HostFake::Transmissions[i].symbols == stop);
  }
  TEST_ASSERT_EQUAL(stoppedAfter, TestFrames::Count(shock));
  TEST_ASSERT_TRUE(HostFake::Transmissions.back().at < start + 1000);
}

TEST_CASE("RFTransmitter picks up a Stop on the next frame, not after the round", "[device_control][rf]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  // Three live shockers, so a round is three frames. The Stop for the last one arrives right after the first frame of
  // a round; it must win before that shocker's next frame instead of waiting for the round to finish.
  const uint16_t kLastShockerId = kShockerId + 2;
  auto lastShock                = TestFrames::Payload(kModel, kLastShockerId, ShockerCommandType::Shock, 80);
  auto lastStop                 = TestFrames::Payload(kModel, kLastShockerId, ShockerCommandType::Vibrate, 0);

  for (uint16_t id = kShockerId; id <= kLastShockerId; id++) {
    TEST_ASSERT_TRUE(tx.SendCommand(kModel, id, ShockerCommandType::Shock, 80, 1000));
  }

  size_t stoppedAfter  = 0;
  HostFake::OnTransmit = [&] {
    if (stoppedAfter == 0 && HostFake::Transmissions.size() == 4) {  // First frame of the second round
      stoppedAfter = HostFake::Transmissions.size();
      tx.SendCommand(kModel, kLastShockerId, ShockerCommandType::Stop, 0, 0);
    }
  };

  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));

  TEST_ASSERT_EQUAL(1, TestFrames::Count(lastShock));  // Only its frame from the first round
  bool sawStop = false;
  for (size_t i = stoppedAfter; i < HostFake::Transmissions.size(); i++) {
    TEST_ASSERT_TRUE(HostFake::Transmissions[i].symbols != lastShock);
    sawStop = sawStop || HostFake::Transmissions[i].symbols == lastStop;
  }
  TEST_ASSERT_TRUE(sawStop);
}

TEST_CASE("RFTransmitter Stop overtakes a backlog and drops that shocker's older commands", "[device_control][rf]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  const uint16_t kOtherShockerId = kShockerId + 1;
  auto shock                     = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 80);
  auto stop                      = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Vibrate, 0);
  auto other                     = TestFrames::Payload(kModel, kOtherShockerId, ShockerCommandType::Vibrate, 30);

  // Queued before the task gets to run, so the Stop lands in front of both.
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 80, 10'000));
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kOtherShockerId, ShockerCommandType::Vibrate, 30, 500));
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Stop, 0, 0));

  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));

  TEST_ASSERT_EQUAL(0, TestFrames::Count(shock));
  TEST_ASSERT_TRUE(TestFrames::Count(stop) > 0);
  TEST_ASSERT_TRUE(TestFrames::Count(other) > 0);  // Other shockers are unaffected

  // Once the backlog is gone, new commands for the stopped shocker are accepted again.
  HostFake::Transmissions.clear();
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 80, 300));
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_TRUE(TestFrames::Count(shock) > 0);
}

TEST_CASE("RFTransmitter backs off on failing transmits and gives up on its sequences", "[device_control][rf]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  HostFake::FailRmtTransmit = true;
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 40, 60'000));

  // Without a back-off the loop would spin on the failing call without ever blocking. With it, the task sleeps after
  // each failure, then drops the sequence and goes back to waiting on its queue (RunTask returns false) well before
  // the command would have ended.
  int64_t start = HostFake::Now;
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_TRUE(HostFake::TaskDelays >= 20);
  TEST_ASSERT_TRUE(HostFake::Now - start < 10'000);
  TEST_ASSERT_TRUE(HostFake::Transmissions.empty());

  // Once RMT works again, new commands go out.
  HostFake::FailRmtTransmit = false;
  auto vibrate              = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Vibrate, 40);
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 40, 300));
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_TRUE(TestFrames::Count(vibrate) > 0);
}

TEST_CASE("RFTransmitter drops commands for an unknown shocker model", "[device_control][rf]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  auto valid = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Vibrate, 40);

  tx.SendCommand(kUnknownModel, kShockerId, ShockerCommandType::Shock, 100, 1000);
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 40, 100));

  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));

  // Only the valid command made it to the air.
  TEST_ASSERT_TRUE(TestFrames::Count(valid) > 0);
  TEST_ASSERT_EQUAL(HostFake::Transmissions.size(), TestFrames::Count(valid) + TestFrames::Count(TestFrames::Terminator(kModel, kShockerId)));
}

TEST_CASE("RFTransmitter exits on destroy", "[device_control][rf]")
{
  HostFake::Reset();
  size_t queuesBefore = HostFake::LiveQueueCount();
  TaskHandle_t task;
  {
    RFTransmitter tx(kPin);
    task = transmitTask();
    TEST_ASSERT_EQUAL(queuesBefore + 1, HostFake::LiveQueueCount());
  }

  TEST_ASSERT_TRUE(HostFake::TaskStopped(task));
  TEST_ASSERT_EQUAL(queuesBefore, HostFake::LiveQueueCount());
}

TEST_CASE("RFTransmitter is not ok when the RMT channel cannot be created", "[device_control][rf]")
{
  HostFake::Reset();
  HostFake::FailRmtChannel = true;

  RFTransmitter tx(kPin);
  TEST_ASSERT_FALSE(tx.ok());
  TEST_ASSERT_FALSE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 10, 100));

  HostFake::Reset();
}

TEST_CASE("PET998DR expires silently alongside a model with a terminator", "[device_control][rf]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);
  constexpr auto model = ShockerModelType::Petrainer998DR;
  TEST_ASSERT_TRUE(tx.SendCommand(model, kShockerId, ShockerCommandType::Vibrate, 10, 200));
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 200));
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Payload(model, kShockerId, ShockerCommandType::Vibrate, 10)) > 0);
  TEST_ASSERT_EQUAL(0, TestFrames::Count(TestFrames::Terminator(model, kShockerId)));
  TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Terminator(kModel, kShockerId)) > 0);
}

TEST_CASE("PET998DR Stop and E-stop go silent after the in-flight frame", "[device_control][rf]")
{
  for (bool emergency : {false, true}) {
    HostFake::Reset();
    RFTransmitter tx(kPin);
    constexpr auto model = ShockerModelType::Petrainer998DR;
    TEST_ASSERT_TRUE(tx.SendCommand(model, kShockerId, ShockerCommandType::Vibrate, 10, 1000));
    HostFake::OnTransmit = [&] {
      if (HostFake::Transmissions.size() != 1) return;
      if (emergency)
        HostFake::EStopped = true;
      else
        tx.SendCommand(model, kShockerId, ShockerCommandType::Stop, 0, 1000);
    };
    TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
    TEST_ASSERT_EQUAL(1, HostFake::Transmissions.size());
  }
}

TEST_CASE("PET998DR zero level cancels queued output and zero duration stays silent", "[device_control][rf]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);
  constexpr auto model = ShockerModelType::Petrainer998DR;
  TEST_ASSERT_TRUE(tx.SendCommand(model, kShockerId, ShockerCommandType::Vibrate, 10, 500));
  TEST_ASSERT_TRUE(tx.SendCommand(model, kShockerId, ShockerCommandType::Vibrate, 0, 500));
  TEST_ASSERT_TRUE(tx.SendCommand(model, kShockerId + 1, ShockerCommandType::Shock, 0, 500));
  TEST_ASSERT_TRUE(tx.SendCommand(model, kShockerId + 2, ShockerCommandType::Vibrate, 10, 0));
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_EQUAL(0, HostFake::Transmissions.size());
}

TEST_CASE("RFTransmitter doesn't resume after an e-stop that came and went within one frame", "[device_control][rf][estop]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  auto live   = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 80);
  auto queued = TestFrames::Payload(kModel, kShockerId + 1, ShockerCommandType::Shock, 80);
  auto fresh  = TestFrames::Payload(kModel, kShockerId + 2, ShockerCommandType::Vibrate, 20);

  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 80, 10'000));

  HostFake::OnTransmit = [&] {
    if (HostFake::Transmissions.size() != 3) return;
    tx.SendCommand(kModel, kShockerId + 1, ShockerCommandType::Shock, 80, 10'000);  // Issued before the trip, still queued
    HostFake::EStopped = true;
    HostFake::EStopped = false;
    tx.SendCommand(kModel, kShockerId + 2, ShockerCommandType::Vibrate, 20, 200);  // Issued after it cleared
  };

  int64_t start = HostFake::Now;
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));

  TEST_ASSERT_EQUAL(3, TestFrames::Count(live));
  TEST_ASSERT_EQUAL(0, TestFrames::Count(queued));
  TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Terminator(kModel, kShockerId)) > 0);
  TEST_ASSERT_TRUE(TestFrames::Count(fresh) > 0);
  TEST_ASSERT_TRUE(HostFake::Transmissions.back().at < start + 1000);
}

TEST_CASE("RFTransmitter drops a command whose e-stop check predates a short e-stop", "[device_control][rf][estop]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  // The sender saw the e-stop clear, then it tripped and cleared before the command was queued.
  const uint32_t before = EStopManager::ActivationCount();
  HostFake::EStopped    = true;
  HostFake::EStopped    = false;
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 80, 1000, true, before));

  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_TRUE(HostFake::Transmissions.empty());
}

TEST_CASE("RFTransmitter exits on a stop request even while the kill command is missing", "[device_control][rf]")
{
  HostFake::Reset();
  std::optional<RFTransmitter> tx(kPin);
  TaskHandle_t task = transmitTask();
  TEST_ASSERT_TRUE(tx->SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 10, 60'000));
  QueueHandle_t queue = HostFake::NewestQueue();

  // The two threads take turns: the second one stops the transmitter mid-frame and waits in the join until the task
  // returned.
  std::mutex mutex;
  std::condition_variable changed;
  bool stopping = false;
  bool finished = false;

  HostFake::OnStopTask = [&] {
    xQueueReset(queue);  // As if the task got to run before the kill command was queued
    std::unique_lock lock(mutex);
    stopping = true;
    changed.notify_all();
    changed.wait(lock, [&] { return finished; });
  };

  std::thread stopper;
  HostFake::OnTransmit = [&] {
    if (HostFake::Transmissions.size() != 2) return;
    stopper = std::thread([&] { tx.reset(); });
    std::unique_lock lock(mutex);
    changed.wait(lock, [&] { return stopping; });
  };

  const bool returned = HostFake::RunTask(task, kBudget);
  const size_t frames = HostFake::Transmissions.size();
  {
    std::scoped_lock lock(mutex);
    finished = true;
    changed.notify_all();
  }
  stopper.join();
  HostFake::Reset();

  TEST_ASSERT_TRUE(returned);
  TEST_ASSERT_EQUAL(2, frames);
}

TEST_CASE("RFTransmitter rebuilds its channel when it can't be re-enabled after a timeout", "[device_control][rf]")
{
  HostFake::Reset();
  const int channelsBefore = HostFake::LiveRmtChannels;
  {
    RFTransmitter tx(kPin);
    TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 40, 60'000));

    HostFake::RmtTimeout    = true;
    HostFake::FailRmtEnable = true;
    TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
    TEST_ASSERT_FALSE(tx.ok());  // Reported, not silently dead
    TEST_ASSERT_EQUAL(channelsBefore, HostFake::LiveRmtChannels);

    // The next command brings it back
    HostFake::RmtTimeout    = false;
    HostFake::FailRmtEnable = false;
    HostFake::Transmissions.clear();
    TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 40, 300));
    TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
    TEST_ASSERT_TRUE(tx.ok());
    TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Vibrate, 40)) > 0);
    TEST_ASSERT_EQUAL(channelsBefore + 1, HostFake::LiveRmtChannels);
  }
  TEST_ASSERT_EQUAL(channelsBefore, HostFake::LiveRmtChannels);
}

TEST_CASE("RFTransmitter leaves a live command alone when a keep-alive comes in for the same shocker", "[device_control][rf]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);

  auto shock        = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 80);
  auto otherPing    = TestFrames::Payload(kModel, kShockerId + 1, ShockerCommandType::Vibrate, 0);
  const int64_t end = HostFake::Now + 2000;
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 80, 2000));

  HostFake::OnTransmit = [&] {
    if (HostFake::Transmissions.size() != 3) return;
    tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 0, 300, false);
    tx.SendCommand(kModel, kShockerId + 1, ShockerCommandType::Vibrate, 0, 300, false);  // Idle, so this one is sent
  };
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));

  // Neither the ping nor its terminators may tell the shocker to stop halfway
  auto otherEnd = TestFrames::Terminator(kModel, kShockerId + 1);
  for (const auto& frame : HostFake::Transmissions) {
    if (frame.at < end && frame.symbols != otherPing && frame.symbols != otherEnd) {
      TEST_ASSERT_TRUE(frame.symbols == shock);
    }
  }
  TEST_ASSERT_TRUE(TestFrames::Count(otherPing) > 0);
  TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Terminator(kModel, kShockerId)) > 0);
}

TEST_CASE("RFTransmitter never sends the payload of a command that expired in the queue", "[device_control][rf]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 80, 300));
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId + 1, ShockerCommandType::Shock, 80, 2000));
  const int64_t end = HostFake::Now + 2000;
  HostFake::Now += 1000;  // The task was held up

  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_EQUAL(0, TestFrames::Count(TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 80)));
  auto late = TestFrames::Payload(kModel, kShockerId + 1, ShockerCommandType::Shock, 80);
  TEST_ASSERT_TRUE(TestFrames::Count(late) > 0);
  for (const auto& frame : HostFake::Transmissions) {
    TEST_ASSERT_TRUE(frame.symbols != late || frame.at < end);  // Waiting in the queue doesn't extend it
  }
}

TEST_CASE("RFTransmitter rejects commands on a full queue, and an e-stop empties it silently", "[device_control][rf][estop]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);
  QueueHandle_t queue = HostFake::NewestQueue();
  for (int i = 0; i < CONFIG_OPENSHOCK_RF_QUEUE_SIZE; i++) {
    TEST_ASSERT_TRUE(tx.SendCommand(kModel, static_cast<uint16_t>(i), ShockerCommandType::Shock, 80, 10'000));
  }

  // Refused after a bounded wait, a Stop included
  for (auto type : {ShockerCommandType::Shock, ShockerCommandType::Stop}) {
    HostFake::LastQueueSendTimeout = portMAX_DELAY;
    TEST_ASSERT_FALSE(tx.SendCommand(kModel, kShockerId, type, 80, 10'000));
    TEST_ASSERT_TRUE(HostFake::LastQueueSendTimeout <= pdMS_TO_TICKS(100));
  }
  TEST_ASSERT_EQUAL(CONFIG_OPENSHOCK_RF_QUEUE_SIZE, HostFake::QueueLength(queue));

  HostFake::EStopped = true;
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_EQUAL(0, HostFake::QueueLength(queue));
  TEST_ASSERT_TRUE(HostFake::Transmissions.empty());

  HostFake::EStopped = false;
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 20, 200));
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Vibrate, 20)) > 0);
  TEST_ASSERT_EQUAL(0, TestFrames::Count(TestFrames::Payload(kModel, 0, ShockerCommandType::Shock, 80)));
}

TEST_CASE("RFTransmitter still sends a terminator when RMT fails as the e-stop trips", "[device_control][rf][estop]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);
  auto shock = TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Shock, 80);
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Shock, 80, 10'000));

  size_t trippedAfter  = 0;
  HostFake::OnTransmit = [&] {
    if (HostFake::Transmissions.size() == 3) {
      trippedAfter              = 3;
      HostFake::EStopped        = true;
      HostFake::FailRmtTransmit = true;
    }
  };
  // Back after the terminator window has passed
  const int64_t recovers = HostFake::Now + 800;
  HostFake::OnIdle       = [&] {
    if (HostFake::Now >= recovers) HostFake::FailRmtTransmit = false;
  };
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));

  TEST_ASSERT_EQUAL(3, trippedAfter);
  TEST_ASSERT_EQUAL(3, TestFrames::Count(shock));
  TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Terminator(kModel, kShockerId)) > 0);
}

TEST_CASE("A Stop from before an E-Stop cannot cancel a fresh command", "[device_control][rf][estop]")
{
  HostFake::Reset();
  RFTransmitter tx(kPin);
  auto old           = EStopManager::ActivationCount();
  HostFake::EStopped = true;
  HostFake::EStopped = false;
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 25, 1000));
  TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Stop, 0, 0, true, old));
  TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
  TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Vibrate, 25)) > 0);
}

TEST_CASE("Channel recovery rechecks E-Stop and expiry before submitting a payload", "[device_control][rf][estop]")
{
  enum class DuringRecovery {
    Trip,
    TripAndClear,
    Expire
  };
  for (auto scenario : {DuringRecovery::Trip, DuringRecovery::TripAndClear, DuringRecovery::Expire}) {
    HostFake::Reset();
    RFTransmitter tx(kPin);
    TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 40, 60000));
    HostFake::RmtTimeout    = true;
    HostFake::FailRmtEnable = true;
    TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
    TEST_ASSERT_FALSE(tx.ok());
    HostFake::RmtTimeout    = false;
    HostFake::FailRmtEnable = false;
    HostFake::Transmissions.clear();

    HostFake::OnRmtEnable = [scenario] {
      if (scenario == DuringRecovery::Expire) {
        HostFake::Now += 500;
      } else {
        HostFake::EStopped = true;
        if (scenario == DuringRecovery::TripAndClear) {
          HostFake::EStopped = false;
        }
      }
    };
    TEST_ASSERT_TRUE(tx.SendCommand(kModel, kShockerId, ShockerCommandType::Vibrate, 40, 300));
    TEST_ASSERT_FALSE(HostFake::RunTask(transmitTask(), kBudget));
    TEST_ASSERT_TRUE(tx.ok());
    TEST_ASSERT_EQUAL(0, TestFrames::Count(TestFrames::Payload(kModel, kShockerId, ShockerCommandType::Vibrate, 40)));
    TEST_ASSERT_TRUE(TestFrames::Count(TestFrames::Terminator(kModel, kShockerId)) > 0);
  }
}
