// VisualStateManager on a board without a status LED
#define VisualStateManager VisualStateManagerNoLed
#include "VisualStateManager.cpp"

#include "unity.h"
#include "visual_fakes.h"

namespace Vsm = OpenShock::VisualStateManagerNoLed;

TEST_CASE("A board without a status LED boots and turns every LED request down", "[led][board]")
{
  BootedOn hub({.ledGpio = -1, .ws2812bGpio = -1});
  TEST_ASSERT_TRUE(Vsm::Init());
  TEST_ASSERT_FALSE(Vsm::HasAnyLed());
  Vsm::RunLedTest();
  TEST_ASSERT_TRUE(Fake.posts.empty());

  auto assertNoLed = [] {
    auto notice = Fake.takeNotice<Vsm::LedStatusNotice>();
    while (notice.has_value() && notice->kind == Vsm::LedStatusNotice::Kind::StatusChanged) {
      notice = Fake.takeNotice<Vsm::LedStatusNotice>();
    }
    TEST_ASSERT_TRUE(notice.has_value());
    TEST_ASSERT_TRUE(notice->error == Vsm::LedRequestError::NoLed);
  };
  Vsm::PreviewLedPattern(1, 1, Vsm::LedPattern::Connected);
  assertNoLed();
  Vsm::PreviewLedColor(1, 2, 1, 1, 1, std::nullopt, LedSignal::Normal);
  assertNoLed();
  Vsm::SetLedDraft(
    1,
    3,
    {
      .mono = Vsm::LedDraftBrightness::Pair {.critical = 1, .normal = 1},
         .rgb = {}
  }
  );
  assertNoLed();
  Vsm::SetLedModeFor(1, 4, LedMode::Off);
  assertNoLed();
  TEST_ASSERT_TRUE(Vsm::GetLedMode() == LedMode::All);
  TEST_ASSERT_EQUAL(0, FakeMono.starts + FakeRgb.starts);
}
