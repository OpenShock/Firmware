#include "unity.h"

#include "UpdateSchedule.h"

using Schedule = OpenShock::OtaUpdateManager::UpdateSchedule;
using Trigger  = Schedule::Trigger;
using Outcome  = Schedule::Outcome;

namespace {
  constexpr int64_t kMinute = 60'000;

  constexpr Schedule::Settings kOff = {.enabled = true, .paused = false, .checkOnStartup = false, .checkPeriodically = false, .intervalMinutes = 30, .allowDirected = true};

  Schedule::Settings With(bool startup, bool periodic)
  {
    Schedule::Settings settings = kOff;
    settings.checkOnStartup     = startup;
    settings.checkPeriodically  = periodic;
    return settings;
  }

  void ExpectNext(Trigger expected, Schedule& schedule, int64_t now, const Schedule::Settings& settings)
  {
    TEST_ASSERT_EQUAL(static_cast<int>(expected), static_cast<int>(schedule.Next(now, settings)));
  }
}  // namespace

TEST_CASE("The startup check happens once, on a definite answer", "[ota][schedule]")
{
  Schedule schedule;
  ExpectNext(Trigger::Startup, schedule, 5, With(true, false));
  TEST_ASSERT_FALSE(schedule.Finish(Trigger::Startup, Outcome::Done, 10));
  ExpectNext(Trigger::None, schedule, 1000 * kMinute, With(true, false));
}

TEST_CASE("A failed startup check is retried with growing delays until it succeeds", "[ota][schedule]")
{
  Schedule schedule;
  int64_t now   = 5;
  int64_t delay = kMinute;
  ExpectNext(Trigger::Startup, schedule, now, With(true, false));
  for (int i = 0; i < 20; ++i) {
    TEST_ASSERT_TRUE(schedule.Finish(Trigger::Startup, Outcome::LookupFailed, now));
    ExpectNext(Trigger::None, schedule, now + delay - 1, With(true, false));
    now += delay;
    ExpectNext(Trigger::Startup, schedule, now, With(true, false));
    delay = delay * 2 > 60 * kMinute ? 60 * kMinute : delay * 2;
  }
  TEST_ASSERT_FALSE(schedule.Finish(Trigger::Startup, Outcome::Done, now));
  ExpectNext(Trigger::None, schedule, now + 1000 * kMinute, With(true, false));
}

TEST_CASE("A failing install is given up on after a few attempts", "[ota][schedule]")
{
  Schedule schedule;
  int64_t now = 0;
  for (int attempt = 1; attempt <= Schedule::kMaxAttempts; ++attempt) {
    ExpectNext(Trigger::Startup, schedule, now, With(true, false));
    TEST_ASSERT_EQUAL(attempt < Schedule::kMaxAttempts, schedule.Finish(Trigger::Startup, Outcome::InstallFailed, now));
    now += 60 * kMinute;
  }
  ExpectNext(Trigger::None, schedule, now, With(true, false));
}

TEST_CASE("Periodic checks keep their interval", "[ota][schedule]")
{
  Schedule schedule;
  ExpectNext(Trigger::None, schedule, 30 * kMinute - 1, With(false, true));
  ExpectNext(Trigger::Periodic, schedule, 30 * kMinute, With(false, true));
  schedule.Finish(Trigger::Periodic, Outcome::Done, 30 * kMinute);
  ExpectNext(Trigger::None, schedule, 60 * kMinute - 1, With(false, true));
  ExpectNext(Trigger::Periodic, schedule, 60 * kMinute, With(false, true));
}

TEST_CASE("A request doesn't wait for a retry, and is itself retried", "[ota][schedule]")
{
  Schedule schedule;
  ExpectNext(Trigger::Startup, schedule, 0, With(true, false));
  schedule.Finish(Trigger::Startup, Outcome::LookupFailed, 0);

  schedule.RequestCheck();
  ExpectNext(Trigger::UserCheck, schedule, 1000, With(true, false));
  TEST_ASSERT_TRUE(schedule.Finish(Trigger::UserCheck, Outcome::LookupFailed, 1000));
  ExpectNext(Trigger::None, schedule, 1000 + kMinute - 1, With(true, false));
  ExpectNext(Trigger::UserCheck, schedule, 1000 + kMinute, With(true, false));
  // It answered what the startup check wanted to know
  TEST_ASSERT_FALSE(schedule.Finish(Trigger::UserCheck, Outcome::Done, 1000 + kMinute));
  ExpectNext(Trigger::None, schedule, 100 * kMinute, With(true, false));
}

TEST_CASE("Requests that keep failing end", "[ota][schedule]")
{
  Schedule schedule;
  schedule.RequestDirected();
  int64_t now = 0;
  for (int attempt = 1; attempt <= Schedule::kMaxAttempts; ++attempt) {
    ExpectNext(Trigger::Directed, schedule, now, kOff);
    schedule.Finish(Trigger::Directed, Outcome::LookupFailed, now);
    now += 60 * kMinute;
  }
  ExpectNext(Trigger::None, schedule, now, kOff);
}

TEST_CASE("Backend requests are taken at most once a minute", "[ota][schedule]")
{
  Schedule schedule;
  schedule.RequestDirected();
  ExpectNext(Trigger::Directed, schedule, 1000, kOff);
  schedule.Finish(Trigger::Directed, Outcome::Done, 1000);
  schedule.RequestDirected();
  ExpectNext(Trigger::None, schedule, 1000 + kMinute - 1, kOff);
  ExpectNext(Trigger::Directed, schedule, 1000 + kMinute, kOff);
}

TEST_CASE("Turning updates off or pausing them drops requests and retries", "[ota][schedule]")
{
  for (bool paused : {false, true}) {
    Schedule::Settings blocked = kOff;
    blocked.enabled            = paused;
    blocked.paused             = paused;

    Schedule schedule;
    schedule.RequestDirected();
    schedule.RequestCheck();
    ExpectNext(Trigger::None, schedule, 0, blocked);
    ExpectNext(Trigger::None, schedule, 10 * kMinute, kOff);

    schedule.RequestCheck();
    ExpectNext(Trigger::UserCheck, schedule, 10 * kMinute, kOff);
    schedule.Finish(Trigger::UserCheck, Outcome::LookupFailed, 10 * kMinute);
    ExpectNext(Trigger::None, schedule, 20 * kMinute, blocked);
    ExpectNext(Trigger::None, schedule, 20 * kMinute, kOff);
  }

  Schedule schedule;
  Schedule::Settings noBackend = kOff;
  noBackend.allowDirected      = false;
  schedule.RequestDirected();
  ExpectNext(Trigger::None, schedule, 0, noBackend);
  ExpectNext(Trigger::None, schedule, 0, kOff);
}
