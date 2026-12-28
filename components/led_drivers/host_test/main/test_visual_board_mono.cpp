// VisualStateManager on a board with only the built-in LED
#define VisualStateManager VisualStateManagerMonoOnly
#include "VisualStateManager.cpp"

#include "unity.h"
#include "visual_fakes.h"

namespace Vsm = OpenShock::VisualStateManagerMonoOnly;

TEST_CASE("A board with only the built-in LED shows every state on it", "[led][board]")
{
  BootedOn hub({.ledGpio = 2, .ws2812bGpio = -1});
  TEST_ASSERT_TRUE(Vsm::Init());
  TEST_ASSERT_FALSE(FakeMono.asleep);         // With an RGB LED next to it this state would leave it dark
  TEST_ASSERT_EQUAL(6, FakeMono.length);
  TEST_ASSERT_EQUAL(8, FakeMono.brightness);  // 2000 of 65535 on the driver's 0-255

  Fake.posts.clear();
  const int starts = FakeMono.starts;
  Vsm::PreviewLedColor(1, 5, 65535, 0, 0, LedType::Rgb, LedSignal::Normal);
  auto notice = Fake.takeNotice<Vsm::LedStatusNotice>();
  TEST_ASSERT_TRUE(notice.has_value() && notice->kind == Vsm::LedStatusNotice::Kind::Failed);
  TEST_ASSERT_TRUE(notice->error == Vsm::LedRequestError::NoLed);
  TEST_ASSERT_FALSE(FakeMono.asleep);
  TEST_ASSERT_EQUAL(starts, FakeMono.starts);

  // Any color but black lights it
  Vsm::PreviewLedColor(1, 6, 0, 0, 1, std::nullopt, LedSignal::Critical);
  TEST_ASSERT_FALSE(FakeMono.asleep);
  TEST_ASSERT_EQUAL(1, FakeMono.length);
  TEST_ASSERT_EQUAL(4, FakeMono.brightness);
  Vsm::PreviewLedColor(1, 7, 0, 0, 0, LedType::Mono, LedSignal::Critical);
  TEST_ASSERT_TRUE(FakeMono.asleep);
  TEST_ASSERT_EQUAL(0, FakeRgb.starts);
}
