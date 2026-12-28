// VisualStateManager on a board with only an RGB LED, booted with saved settings that differ from the defaults
#define VisualStateManager VisualStateManagerRgbOnly
#include "VisualStateManager.cpp"

#include "unity.h"
#include "visual_fakes.h"

namespace Vsm = OpenShock::VisualStateManagerRgbOnly;

TEST_CASE("A board with only an RGB LED boots with the saved settings and turns down the other LED", "[led][board]")
{
  Config::LedConfig saved;
  saved.mode                                        = LedMode::CriticalOnly;
  saved.Brightness(LedType::Rgb, LedSignal::Normal) = 1234;
  BootedOn hub({.ledGpio = -1, .ws2812bGpio = 5}, saved);
  TEST_ASSERT_TRUE(Vsm::Init());
  TEST_ASSERT_TRUE(Vsm::GetLedMode() == LedMode::CriticalOnly);
  TEST_ASSERT_EQUAL(1234, Vsm::GetLedBrightness(LedType::Rgb, LedSignal::Normal));
  TEST_ASSERT_TRUE(FakeRgb.asleep);
  TEST_ASSERT_TRUE(Vsm::SetLedMode(LedMode::All));
  TEST_ASSERT_EQUAL(1234, FakeRgb.brightness);
  TEST_ASSERT_FALSE(Vsm::HasLed(LedType::Mono));

  // A color for the LED it doesn't have fails, and leaves the one it has alone
  Fake.posts.clear();
  const int starts = FakeRgb.starts;
  Vsm::PreviewLedColor(1, 5, 65535, 0, 0, LedType::Mono, LedSignal::Normal);
  auto notice = Fake.takeNotice<Vsm::LedStatusNotice>();
  TEST_ASSERT_TRUE(notice.has_value() && notice->kind == Vsm::LedStatusNotice::Kind::Failed);
  TEST_ASSERT_TRUE(notice->error == Vsm::LedRequestError::NoLed);
  TEST_ASSERT_EQUAL(5, notice->seq);
  TEST_ASSERT_FALSE(FakeRgb.asleep);
  TEST_ASSERT_EQUAL(starts, FakeRgb.starts);
  TEST_ASSERT_FALSE(Vsm::GetLedStatus().display.has_value());

  Vsm::SetLedDraft(
    1,
    6,
    {
      .mono = Vsm::LedDraftBrightness::Pair {.critical = 1, .normal = 1},
         .rgb = {}
  }
  );
  notice = Fake.takeNotice<Vsm::LedStatusNotice>();
  TEST_ASSERT_TRUE(notice.has_value() && notice->error == Vsm::LedRequestError::NoLed);

  Vsm::PreviewLedColor(1, 7, 0, 0, 65535, std::nullopt, LedSignal::Normal);
  TEST_ASSERT_EQUAL(65535, FakeRgb.color[2]);
  TEST_ASSERT_EQUAL(0, FakeMono.starts);
}
