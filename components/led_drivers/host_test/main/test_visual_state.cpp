#include <freertos/FreeRTOS.h>  // Before SimpleMutex.h, which needs it included first

#include "unity.h"

#include "enums/GatewayClientState.h"
#include "estop/EStopState.h"
#include "events/Events.h"
#include "led_drivers/FakeLed.h"
#include "visual/LedConfig.h"
#include "visual/VisualStateManager.h"
#include "visual_fakes.h"

#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/task.h>

#include <atomic>
#include <optional>
#include <vector>

using namespace OpenShock;

static void setEStop(EStopState state)
{
  Fake.handlers.event(nullptr, OPENSHOCK_EVENTS, OPENSHOCK_EVENT_ESTOP_STATE_CHANGED, &state);
}

static void init()
{
  static bool done = false;
  if (!done) {
    TEST_ASSERT_TRUE(VisualStateManager::Init());
    done = true;
  }
  Fake.failPosts            = false;
  Config::FailLedConfigSave = false;
  VisualStateManager::ReleaseLedOverrides(1);
  VisualStateManager::ReleaseLedOverrides(2);
  setEStop(EStopState::Idle);
  Fake.posts.clear();
}

static VisualStateManager::LedDraftBrightness draft(uint16_t value)
{
  VisualStateManager::LedDraftBrightness brightness;
  brightness.rgb = {.critical = value, .normal = value};
  return brightness;
}

using VisualStateManager::LedOverrideEnd;
using VisualStateManager::LedOverrideLayer;
using VisualStateManager::LedPattern;
using VisualStateManager::LedRequestError;
using VisualStateManager::LedShowing;
using Notice = VisualStateManager::LedStatusNotice;

// The oldest notice not yet taken that reports more than a status change
static std::optional<Notice> takeNotice()
{
  while (auto notice = Fake.takeNotice<Notice>()) {
    if (notice->kind != Notice::Kind::StatusChanged) {
      return notice;
    }
  }
  return std::nullopt;
}

static void assertFailed(LedRequestError error, uint8_t owner, uint16_t seq)
{
  auto notice = takeNotice();
  TEST_ASSERT_TRUE(notice.has_value());
  TEST_ASSERT_TRUE(notice->kind == Notice::Kind::Failed);
  TEST_ASSERT_TRUE(notice->error == error);
  TEST_ASSERT_EQUAL(owner, notice->owner);
  TEST_ASSERT_EQUAL(seq, notice->seq);
}

static void assertEnded(LedOverrideLayer layer, LedOverrideEnd reason, uint8_t owner, uint16_t seq)
{
  auto notice = takeNotice();
  TEST_ASSERT_TRUE(notice.has_value());
  TEST_ASSERT_TRUE(notice->kind == Notice::Kind::Ended);
  TEST_ASSERT_TRUE(notice->layer == layer);
  TEST_ASSERT_TRUE(notice->reason == reason);
  TEST_ASSERT_EQUAL(owner, notice->owner);
  TEST_ASSERT_EQUAL(seq, notice->seq);
}

// Moves the clock and runs the override timer, as the event loop does when it fires
static void advanceMs(int64_t ms)
{
  Fake.now += ms * 1000;
  Fake.handlers.event(nullptr, OPENSHOCK_EVENTS, OPENSHOCK_EVENT_LED_OVERRIDE_DUE, nullptr);
}

TEST_CASE("Streamed drafts don't restart a critical pattern", "[led][visual]")
{
  init();
  for (EStopState state : {EStopState::Active, EStopState::ActiveClearing, EStopState::AwaitingRelease}) {
    setEStop(state);
    const int rgbStarts  = FakeRgb.starts;
    const int monoStarts = FakeMono.starts;
    for (uint16_t i = 0; i < 50; ++i) {
      Fake.now += 40'000;
      VisualStateManager::SetLedDraft(1, i, draft(i * 100));
    }
    TEST_ASSERT_EQUAL(rgbStarts, FakeRgb.starts);
    TEST_ASSERT_EQUAL(monoStarts, FakeMono.starts);
    TEST_ASSERT_EQUAL(3000, FakeRgb.brightness);  // The saved one, not the draft
  }

  // The draft applies once the hub's state is no longer critical
  setEStop(EStopState::Idle);
  TEST_ASSERT_EQUAL(4900, FakeRgb.brightness);
  const int starts = FakeRgb.starts;
  VisualStateManager::SetLedDraft(1, 60, draft(5000));
  TEST_ASSERT_EQUAL(starts + 1, FakeRgb.starts);
}

TEST_CASE("A saved critical brightness applies during a critical state", "[led][visual]")
{
  init();
  setEStop(EStopState::Active);
  const uint16_t before = Config::TestLedConfig.Brightness(LedType::Rgb, LedSignal::Critical);
  TEST_ASSERT_TRUE(VisualStateManager::SetLedBrightness(LedType::Rgb, LedSignal::Critical, 3500));
  TEST_ASSERT_EQUAL(3500, FakeRgb.brightness);
  TEST_ASSERT_TRUE(VisualStateManager::SetLedBrightness(LedType::Rgb, LedSignal::Critical, before));

  Config::FailLedConfigSave = true;
  TEST_ASSERT_FALSE(VisualStateManager::SetLedBrightness(LedType::Rgb, LedSignal::Critical, 3500));
  TEST_ASSERT_EQUAL(before, FakeRgb.brightness);
  TEST_ASSERT_EQUAL(before, VisualStateManager::GetLedBrightness(LedType::Rgb, LedSignal::Critical));
}

TEST_CASE("A settings change the event queue had no room for is posted later", "[led][visual]")
{
  init();
  Fake.failPosts = true;
  TEST_ASSERT_TRUE(VisualStateManager::SetLedMode(LedMode::CriticalOnly));
  TEST_ASSERT_TRUE(FakeRgb.asleep);
  TEST_ASSERT_TRUE(Fake.timerArmed);
  Fake.failPosts = false;
  Fake.handlers.event(nullptr, OPENSHOCK_EVENTS, OPENSHOCK_EVENT_LED_OVERRIDE_DUE, nullptr);
  TEST_ASSERT_EQUAL(1, Fake.takePosts(OPENSHOCK_EVENT_LED_CONFIG_CHANGED));
  Fake.handlers.event(nullptr, OPENSHOCK_EVENTS, OPENSHOCK_EVENT_LED_OVERRIDE_DUE, nullptr);
  TEST_ASSERT_EQUAL(0, Fake.takePosts(OPENSHOCK_EVENT_LED_CONFIG_CHANGED));
  TEST_ASSERT_TRUE(VisualStateManager::SetLedMode(LedMode::All));
}

TEST_CASE("LED notice IDs are assigned before retries and survive reuse of the request sequence", "[led][visual]")
{
  init();
  VisualStateManager::SetLedDraft(1, 1, draft(9000));
  Fake.posts.clear();
  Fake.failPosts = true;
  VisualStateManager::ReportLedRequestFailed(1, 1, LedRequestError::InvalidValue);
  const auto failedId = VisualStateManager::LastLedNoticeId();
  VisualStateManager::ReleaseLedOverrides(1);
  const auto cutoff = VisualStateManager::LastLedNoticeId();
  TEST_ASSERT_TRUE(failedId != 0 && failedId < cutoff);

  // A replacement connection issues its own request with the same slot and sequence.
  Fake.failPosts = false;
  VisualStateManager::ReportLedRequestFailed(1, 1, LedRequestError::NotHeld);
  auto failed  = takeNotice();
  auto ended   = takeNotice();
  auto current = takeNotice();
  TEST_ASSERT_TRUE(failed && failed->kind == Notice::Kind::Failed && failed->noticeId == failedId);
  TEST_ASSERT_TRUE(ended && ended->kind == Notice::Kind::Ended && ended->noticeId == cutoff);
  TEST_ASSERT_TRUE(current && current->kind == Notice::Kind::Failed && current->noticeId > cutoff);
}

TEST_CASE("A full notice backlog drains before a recovered queue receives the completion", "[led][visual]")
{
  init();
  VisualStateManager::PreviewLedPattern(1, 1, LedPattern::Connected);
  Fake.failPosts = true;
  for (uint16_t seq = 1; seq <= 16; ++seq) {
    VisualStateManager::ReportLedRequestFailed(2, seq, LedRequestError::NotHeld);
  }
  Fake.failPosts = false;
  VisualStateManager::StopLedOverride(1, 2, LedOverrideLayer::Display);
  for (uint16_t seq = 1; seq <= 16; ++seq) {
    assertFailed(LedRequestError::NotHeld, 2, seq);
  }
  assertEnded(LedOverrideLayer::Display, LedOverrideEnd::Stopped, 1, 2);
  TEST_ASSERT_FALSE(Fake.timerArmed);
}

TEST_CASE("Asking for a preview again plays it from the start", "[led][visual]")
{
  init();
  VisualStateManager::PreviewLedPattern(1, 1, VisualStateManager::LedPattern::CriticalError);
  const int starts = FakeRgb.starts;
  VisualStateManager::PreviewLedPattern(1, 2, VisualStateManager::LedPattern::CriticalError);
  TEST_ASSERT_EQUAL(starts + 1, FakeRgb.starts);
}

TEST_CASE("The LED test gives way to an E-Stop and shows its step again once that clears", "[led][visual]")
{
  init();
  VisualStateManager::PreviewLedColor(1, 1, 0, 65535, 0, std::nullopt, LedSignal::Normal);
  const int monoStarts              = FakeMono.starts;
  static std::atomic<bool> finished = false;
  TEST_ASSERT_EQUAL(pdPASS, xTaskCreate([](void*) {
    VisualStateManager::RunLedTest();
    finished = true;
    vTaskDelete(nullptr);
  }, "LedTest", 16384, nullptr, 1, nullptr));
  // The mono sweep must not leave the previous RGB preview running.
  for (int i = 0; i < 100 && FakeMono.starts == monoStarts; ++i) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  const bool rgbDarkDuringMono = FakeRgb.asleep;

  // Into the test's solid red, the first step with a one-state RGB pattern
  for (int i = 0; i < 600 && !(FakeRgb.length == 1 && !FakeRgb.asleep && FakeRgb.color[0] == 255); ++i) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  const void* step = FakeRgb.pattern;
  TEST_ASSERT_EQUAL(100'000, FakeRgb.firstMs);

  // It turns overrides down, and a setting saved meanwhile waits for it to finish
  Fake.posts.clear();
  VisualStateManager::PreviewLedPattern(1, 7, VisualStateManager::LedPattern::Connected);
  assertFailed(LedRequestError::LedTestRunning, 1, 7);
  VisualStateManager::SetLedDraft(2, 8, draft(9000));
  assertFailed(LedRequestError::LedTestRunning, 2, 8);
  VisualStateManager::CommitLedDraft(2, 9);
  assertFailed(LedRequestError::NotHeld, 2, 9);
  TEST_ASSERT_TRUE(VisualStateManager::SetLedBrightness(LedType::Rgb, LedSignal::Normal, 4100));
  TEST_ASSERT_TRUE(step == FakeRgb.pattern);
  TEST_ASSERT_EQUAL(65535, FakeRgb.brightness);
  TEST_ASSERT_TRUE(VisualStateManager::GetLedStatus().showing == LedShowing::Test);

  setEStop(EStopState::Active);
  TEST_ASSERT_EQUAL(500, FakeRgb.firstMs);
  TEST_ASSERT_EQUAL(500, FakeMono.firstMs);
  TEST_ASSERT_EQUAL(3000, FakeRgb.brightness);
  TEST_ASSERT_TRUE(VisualStateManager::GetLedStatus().showing == VisualStateManager::LedShowing::Live);

  setEStop(EStopState::Idle);
  TEST_ASSERT_TRUE(step == FakeRgb.pattern);
  TEST_ASSERT_EQUAL(65535, FakeRgb.brightness);
  TEST_ASSERT_TRUE(FakeMono.asleep);

  // A real clearing pattern must keep its phase through the end of the diagnostic.
  setEStop(EStopState::ActiveClearing);
  const int criticalStarts = FakeRgb.starts;
  for (int i = 0; i < 400 && !finished; ++i) {
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  TEST_ASSERT_TRUE(finished);
  TEST_ASSERT_EQUAL(criticalStarts, FakeRgb.starts);
  setEStop(EStopState::Idle);
  TEST_ASSERT_EQUAL(4100, FakeRgb.brightness);  // Back to the live state, at the brightness saved during the test
  TEST_ASSERT_TRUE(VisualStateManager::SetLedBrightness(LedType::Rgb, LedSignal::Normal, 4000));
  TEST_ASSERT_TRUE(rgbDarkDuringMono);
}

TEST_CASE("The LED mode decides which states show, but not a preview", "[led][visual]")
{
  init();
  auto showing = [] {
    return VisualStateManager::GetLedStatus().showing;
  };

  TEST_ASSERT_TRUE(VisualStateManager::SetLedMode(LedMode::Off));
  TEST_ASSERT_TRUE(FakeRgb.asleep && FakeMono.asleep);
  TEST_ASSERT_TRUE(showing() == LedShowing::Hidden);
  setEStop(EStopState::Active);
  TEST_ASSERT_TRUE(FakeRgb.asleep && FakeMono.asleep);
  TEST_ASSERT_TRUE(showing() == LedShowing::Hidden);

  // Asked for while an E-Stop is on: that keeps the LEDs, dark as they are, and the preview shows once it clears
  VisualStateManager::PreviewLedPattern(1, 1, LedPattern::EStopClearing);
  TEST_ASSERT_TRUE(FakeRgb.asleep && FakeMono.asleep);
  setEStop(EStopState::Idle);
  TEST_ASSERT_TRUE(showing() == LedShowing::Pattern);
  TEST_ASSERT_FALSE(FakeRgb.asleep || FakeMono.asleep);
  TEST_ASSERT_EQUAL(3000, FakeRgb.brightness);
  VisualStateManager::StopLedOverride(1, 2, LedOverrideLayer::Display);
  TEST_ASSERT_TRUE(FakeRgb.asleep && FakeMono.asleep);

  TEST_ASSERT_TRUE(VisualStateManager::SetLedMode(LedMode::CriticalOnly));
  TEST_ASSERT_TRUE(FakeRgb.asleep && FakeMono.asleep);
  setEStop(EStopState::Active);
  TEST_ASSERT_FALSE(FakeRgb.asleep || FakeMono.asleep);
  TEST_ASSERT_TRUE(showing() == LedShowing::Live);
  setEStop(EStopState::Idle);
  TEST_ASSERT_TRUE(FakeRgb.asleep && FakeMono.asleep);

  TEST_ASSERT_TRUE(VisualStateManager::SetLedMode(LedMode::All));
  TEST_ASSERT_FALSE(FakeRgb.asleep);
}

TEST_CASE("Each override layer has one owner, and the others are told", "[led][visual]")
{
  init();
  VisualStateManager::PreviewLedColor(1, 10, 65535, 0, 0, std::nullopt, LedSignal::Normal);
  VisualStateManager::SetLedDraft(1, 11, draft(9000));
  TEST_ASSERT_EQUAL(9000, FakeRgb.brightness);
  TEST_ASSERT_EQUAL(65535, FakeRgb.color[0]);
  TEST_ASSERT_FALSE(FakeMono.asleep);

  // Client 2 takes the display; the draft stays client 1's and applies to what client 2 shows
  Fake.posts.clear();
  VisualStateManager::PreviewLedColor(2, 1, 0, 65535, 0, LedType::Rgb, LedSignal::Critical);
  assertEnded(LedOverrideLayer::Display, LedOverrideEnd::Replaced, 1, 10);
  TEST_ASSERT_EQUAL(65535, FakeRgb.color[1]);
  TEST_ASSERT_TRUE(FakeMono.asleep);
  TEST_ASSERT_EQUAL(9000, FakeRgb.brightness);

  // Neither can end or save what the other holds
  VisualStateManager::StopLedOverride(1, 12, LedOverrideLayer::Display);
  assertFailed(LedRequestError::NotHeld, 1, 12);
  VisualStateManager::CommitLedDraft(2, 2);
  assertFailed(LedRequestError::NotHeld, 2, 2);
  auto status = VisualStateManager::GetLedStatus();
  TEST_ASSERT_EQUAL(2, status.display->owner);
  TEST_ASSERT_EQUAL(1, status.draft->owner);

  VisualStateManager::ReleaseLedOverrides(2);
  assertEnded(LedOverrideLayer::Display, LedOverrideEnd::OwnerLeft, 2, 1);
  TEST_ASSERT_TRUE(VisualStateManager::GetLedStatus().showing == LedShowing::Live);
  TEST_ASSERT_EQUAL(9000, FakeRgb.brightness);
  VisualStateManager::ReleaseLedOverrides(1);
  assertEnded(LedOverrideLayer::Draft, LedOverrideEnd::OwnerLeft, 1, 11);
  TEST_ASSERT_EQUAL(4000, FakeRgb.brightness);
  TEST_ASSERT_FALSE(takeNotice().has_value());
}

TEST_CASE("An override ends by itself once its owner goes quiet", "[led][visual]")
{
  init();
  VisualStateManager::SetLedDraft(1, 1, draft(9000));
  VisualStateManager::PreviewLedColor(1, 2, 1, 1, 1, std::nullopt, LedSignal::Normal);
  TEST_ASSERT_TRUE(Fake.timerArmed);

  advanceMs(VisualStateManager::kColorPreviewTimeoutMs - 1);
  TEST_ASSERT_TRUE(VisualStateManager::GetLedStatus().display.has_value());
  VisualStateManager::PreviewLedColor(1, 3, 2, 2, 2, std::nullopt, LedSignal::Normal);  // Sent again: starts over
  advanceMs(VisualStateManager::kColorPreviewTimeoutMs - 1);
  TEST_ASSERT_FALSE(takeNotice().has_value());
  advanceMs(1);
  assertEnded(LedOverrideLayer::Display, LedOverrideEnd::Expired, 1, 3);
  TEST_ASSERT_EQUAL(9000, FakeRgb.brightness);  // The draft has its own deadline

  advanceMs(VisualStateManager::kDraftBrightnessTimeoutMs);
  assertEnded(LedOverrideLayer::Draft, LedOverrideEnd::Expired, 1, 1);
  TEST_ASSERT_EQUAL(4000, FakeRgb.brightness);
  TEST_ASSERT_EQUAL(4000, Config::TestLedConfig.Brightness(LedType::Rgb, LedSignal::Normal));
  TEST_ASSERT_FALSE(Fake.timerArmed);

  // A pattern shows for two of its cycles, within bounds: these are the longest and the shortest
  VisualStateManager::PreviewLedPattern(1, 4, LedPattern::Connected);
  TEST_ASSERT_EQUAL(VisualStateManager::kPatternPreviewMaxMs, VisualStateManager::GetLedStatus().display->timeoutMs);
  VisualStateManager::PreviewLedPattern(1, 5, LedPattern::CriticalError);
  TEST_ASSERT_EQUAL(VisualStateManager::kPatternPreviewMinMs, VisualStateManager::GetLedStatus().display->timeoutMs);
}

TEST_CASE("Clearing an E-Stop cannot revive a preview whose timer event is delayed", "[led][visual]")
{
  init();
  setEStop(EStopState::Active);
  VisualStateManager::PreviewLedColor(1, 5, 0, 65535, 0, std::nullopt, LedSignal::Normal);
  Fake.now += VisualStateManager::kColorPreviewTimeoutMs * 1000;
  setEStop(EStopState::Idle);
  assertEnded(LedOverrideLayer::Display, LedOverrideEnd::Expired, 1, 5);
  TEST_ASSERT_TRUE(VisualStateManager::GetLedStatus().showing == LedShowing::Live);
  advanceMs(1);
  TEST_ASSERT_FALSE(takeNotice().has_value());
}

TEST_CASE("A late timer event cannot extend the deadline for saving a draft", "[led][visual]")
{
  init();
  const auto before = Config::TestLedConfig.Brightness(LedType::Rgb, LedSignal::Normal);
  VisualStateManager::SetLedDraft(1, 10, draft(9000));
  Fake.now += VisualStateManager::kDraftBrightnessTimeoutMs * 1000;
  VisualStateManager::CommitLedDraft(1, 11);
  assertEnded(LedOverrideLayer::Draft, LedOverrideEnd::Expired, 1, 10);
  assertFailed(LedRequestError::NotHeld, 1, 11);
  TEST_ASSERT_EQUAL(before, Config::TestLedConfig.Brightness(LedType::Rgb, LedSignal::Normal));
  TEST_ASSERT_EQUAL(before, FakeRgb.brightness);
  TEST_ASSERT_FALSE(Fake.timerArmed);
}

TEST_CASE("A draft is saved only when its owner says so, and survives a failed save", "[led][visual]")
{
  init();
  const Config::LedConfig before = Config::TestLedConfig;
  VisualStateManager::SetLedDraft(1, 1, draft(9000));
  TEST_ASSERT_EQUAL(4000, Config::TestLedConfig.Brightness(LedType::Rgb, LedSignal::Normal));

  Config::FailLedConfigSave = true;
  VisualStateManager::CommitLedDraft(1, 2);
  assertFailed(LedRequestError::SaveFailed, 1, 2);
  TEST_ASSERT_EQUAL(9000, FakeRgb.brightness);
  TEST_ASSERT_EQUAL(4000, VisualStateManager::GetLedBrightness(LedType::Rgb, LedSignal::Normal));

  Config::FailLedConfigSave = false;
  const int starts          = FakeRgb.starts;
  VisualStateManager::CommitLedDraft(1, 3);
  assertEnded(LedOverrideLayer::Draft, LedOverrideEnd::Committed, 1, 3);
  TEST_ASSERT_EQUAL(1, Fake.takePosts(OPENSHOCK_EVENT_LED_CONFIG_CHANGED));
  TEST_ASSERT_EQUAL(starts, FakeRgb.starts);  // Already showing it
  TEST_ASSERT_EQUAL(9000, Config::TestLedConfig.Brightness(LedType::Rgb, LedSignal::Critical));
  TEST_ASSERT_EQUAL(9000, Config::TestLedConfig.Brightness(LedType::Rgb, LedSignal::Normal));
  TEST_ASSERT_EQUAL(1000, Config::TestLedConfig.Brightness(LedType::Mono, LedSignal::Critical));  // Not in the draft
  TEST_ASSERT_EQUAL(2000, Config::TestLedConfig.Brightness(LedType::Mono, LedSignal::Normal));
  TEST_ASSERT_FALSE(VisualStateManager::GetLedStatus().draft.has_value());

  VisualStateManager::SetLedModeFor(1, 4, LedMode::All);  // The mode it already is: nothing to report
  TEST_ASSERT_FALSE(takeNotice().has_value());
  Config::FailLedConfigSave = true;
  VisualStateManager::SetLedModeFor(1, 5, LedMode::Off);
  assertFailed(LedRequestError::SaveFailed, 1, 5);
  TEST_ASSERT_TRUE(VisualStateManager::GetLedMode() == LedMode::All);
  Config::FailLedConfigSave = false;

  TEST_ASSERT_TRUE(VisualStateManager::UpdateLedConfig([&](Config::LedConfig& led) {
    led = before;
    return true;
  }));
}
