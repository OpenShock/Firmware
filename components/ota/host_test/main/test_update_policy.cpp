#include "unity.h"

#include "UpdatePolicy.h"

#include <string>

using namespace OpenShock;
using namespace OpenShock::OtaPolicy;

static constexpr int64_t kMinute = 60'000;

TEST_CASE("Only a hub on the untouched 1.x layout may go back to 1.x", "[ota]")
{
  auto verdict = [](bool cfg, bool www) {
    return CheckInstall(1, {.hasCfg = cfg, .hasWww = www, .configMigrated = cfg});
  };
  TEST_ASSERT_TRUE(verdict(false, false) == InstallVerdict::Allowed);
  TEST_ASSERT_TRUE(verdict(true, false) == InstallVerdict::LayoutTooNew);  // 1.6 panics without its config partition
  TEST_ASSERT_TRUE(verdict(false, true) == InstallVerdict::LayoutTooNew);
  TEST_ASSERT_TRUE(verdict(true, true) == InstallVerdict::LayoutTooNew);
}

TEST_CASE("2.x is only installed once both the config and the portal partition are migrated", "[ota]")
{
  for (int bits = 0; bits < 8; ++bits) {
    const StorageLayout layout {.hasCfg = (bits & 1) != 0, .hasWww = (bits & 2) != 0, .configMigrated = (bits & 4) != 0};
    for (uint16_t major : {2, 3}) {
      TEST_ASSERT_TRUE((CheckInstall(major, layout) == InstallVerdict::Allowed) == (bits == 7));
    }
  }
}

// Runs an install whose step `failing` fails, and returns the steps that ran
static std::string Run(char failing, InstallResult expected)
{
  std::string ran;
  auto step = [&](char name) {
    ran += name;
    return name != failing;
  };
  auto app = [&] {
    return step('a');
  };
  auto portal = [&] {
    return step('p');
  };
  auto record = [&] {
    return step('r');
  };
  auto select = [&] {
    return step('s');
  };
  auto undo = [&] {
    ran += 'u';
  };
  TEST_ASSERT_TRUE(RunInstall({app, portal, record, select, undo}) == expected);
  return ran;
}

TEST_CASE("An install flashes the app before the portal and selects the slot last", "[ota]")
{
  TEST_ASSERT_EQUAL_STRING("aprs", Run('-', InstallResult::Installed).c_str());
}

TEST_CASE("An install stops at the step that fails", "[ota]")
{
  TEST_ASSERT_EQUAL_STRING("a", Run('a', InstallResult::AppFailed).c_str());        // the portal is never touched
  TEST_ASSERT_EQUAL_STRING("ap", Run('p', InstallResult::PortalFailed).c_str());
  TEST_ASSERT_EQUAL_STRING("apru", Run('r', InstallResult::RecordFailed).c_str());  // the new app is not selected
  TEST_ASSERT_EQUAL_STRING("aprsu", Run('s', InstallResult::SelectFailed).c_str());
}

TEST_CASE("A startup check without an answer is retried, a bounded number of times", "[ota]")
{
  const CheckSchedule::Settings settings {.onStartup = true, .periodically = false, .intervalMinutes = 30};
  CheckSchedule schedule;
  int checks = 0;
  for (int64_t now = 1000; now < 48 * 60 * kMinute; now += 5000) {
    if (schedule.due(now, settings, false, false)) {
      ++checks;
      schedule.started(now);
      schedule.finished(now, false);
    }
  }
  TEST_ASSERT_EQUAL_INT(1 + Retry::kMaxRetries, checks);
}

TEST_CASE("An answered startup check is not repeated", "[ota]")
{
  const CheckSchedule::Settings settings {.onStartup = true, .periodically = false, .intervalMinutes = 30};
  CheckSchedule schedule;
  schedule.started(1000);
  schedule.finished(1000, false);
  TEST_ASSERT_FALSE(schedule.due(1000 + kMinute - 1, settings, false, false));
  TEST_ASSERT_TRUE(schedule.due(1000 + kMinute, settings, false, false));
  schedule.started(1000 + kMinute);
  schedule.finished(1000 + kMinute, true);
  TEST_ASSERT_FALSE(schedule.due(1000 + 1000 * kMinute, settings, false, false));
  TEST_ASSERT_TRUE(schedule.due(1000 + 1000 * kMinute, settings, false, true));  // unless the user asks
}

TEST_CASE("Periodic and requested checks keep their spacing", "[ota]")
{
  const CheckSchedule::Settings periodic {.onStartup = false, .periodically = true, .intervalMinutes = 30};
  CheckSchedule schedule;
  TEST_ASSERT_FALSE(schedule.due(1000, periodic, false, false));
  TEST_ASSERT_TRUE(schedule.due(30 * kMinute, periodic, false, false));
  TEST_ASSERT_TRUE(schedule.due(1000, periodic, true, false));  // the first request at once
  schedule.started(1000);
  schedule.finished(1000, true);
  TEST_ASSERT_FALSE(schedule.due(2000, periodic, true, false));
  TEST_ASSERT_TRUE(schedule.due(1000 + kMinute, periodic, true, false));

  schedule.finished(2000, false);
  schedule.cancelRetry();
  TEST_ASSERT_FALSE(schedule.due(1000 + 2 * kMinute, periodic, false, false));
}

TEST_CASE("A boot is judged by what runs, not only by the recorded step", "[ota]")
{
  auto expect = [](BootEvidence evidence, OtaUpdateStep step, bool failed) {
    const BootVerdict verdict = ClassifyBoot(evidence);
    TEST_ASSERT_TRUE(verdict.step == step);
    TEST_ASSERT_TRUE(verdict.targetFailed == failed);
  };
  // Installed by 1.x, which records no target
  expect({OtaUpdateStep::Updated, false, false, false, true}, OtaUpdateStep::Updated, false);
  // The new firmware's first boot, whatever state an older image left on the other slot
  expect({OtaUpdateStep::Updated, true, true, true, true}, OtaUpdateStep::Updated, false);
  // Downgraded to 1.x, which leaves its own version recorded as the target, and updated from there again
  expect({OtaUpdateStep::Updated, true, false, false, true}, OtaUpdateStep::Updated, false);
  expect({OtaUpdateStep::Updated, true, false, true, true}, OtaUpdateStep::Updated, false);
  // Cut short during its checks, on a bootloader that does not roll back: still this image's first boot
  expect({OtaUpdateStep::Validating, true, true, false, true}, OtaUpdateStep::Updated, false);
  // Power cut between recording the update and selecting its slot: the old firmware runs
  expect({OtaUpdateStep::Updated, true, false, false, false}, OtaUpdateStep::None, false);
  // Rolled back by the bootloader before, during and after the new firmware's Init
  expect({OtaUpdateStep::Updated, true, false, true, false}, OtaUpdateStep::RollingBack, true);
  expect({OtaUpdateStep::Validating, true, false, true, false}, OtaUpdateStep::Validating, true);
  expect({OtaUpdateStep::RollingBack, true, false, true, false}, OtaUpdateStep::RollingBack, true);
}

TEST_CASE("The first boot is checked with and without bootloader rollback", "[ota]")
{
  for (auto step : {OtaUpdateStep::None, OtaUpdateStep::Updated, OtaUpdateStep::Validating, OtaUpdateStep::Validated, OtaUpdateStep::RollingBack}) {
    for (bool store : {false, true}) {
      TEST_ASSERT_TRUE(NeedsValidation(true, false, step, store));
      TEST_ASSERT_FALSE(NeedsValidation(false, false, step, store));  // valid, or flashed over USB
    }
  }
  // NEW: no rollback support
  TEST_ASSERT_TRUE(NeedsValidation(false, true, OtaUpdateStep::Updated, true));
  TEST_ASSERT_TRUE(NeedsValidation(false, true, OtaUpdateStep::Validating, true));
  TEST_ASSERT_FALSE(NeedsValidation(false, true, OtaUpdateStep::None, true));  // failed, with nothing to go back to
  TEST_ASSERT_TRUE(NeedsValidation(false, true, OtaUpdateStep::None, false));  // the step of a store that is not there
}
