// Separate instance so we can step the event handler and the diagnostic task independently.
#define VisualStateManager VisualStateManagerPreemption
#include "VisualStateManager.cpp"

#include "unity.h"
#include "visual_fakes.h"

namespace Vsm = OpenShock::VisualStateManagerPreemption;

TEST_CASE("A diagnostic step can resume before the Idle event finishes applying", "[led][visual]")
{
  bool initialized;
  uint32_t criticalStepMs;
  bool monoAsleep, rgbAsleep;
  {
    BootedOn hub({.ledGpio = 2, .ws2812bGpio = 5});
    initialized      = Vsm::Init();
    s_ledTestActive  = true;
    EStopState state = EStopState::Active;
    handleOpenShockEStopStateChanged(&state);
    updateVisualState();
    criticalStepMs = FakeRgb.firstMs;

    // The event task clears the flags, then the mono sweep takes the mutex first.
    state = EStopState::Idle;
    handleOpenShockEStopStateChanged(&state);
    testStep([] { s_monoLedDriver->SetPattern(kSolidOnPattern); });
    updateVisualState();
    monoAsleep = FakeMono.asleep;
    rgbAsleep  = FakeRgb.asleep;
  }
  TEST_ASSERT_TRUE(initialized);
  TEST_ASSERT_EQUAL(500, criticalStepMs);
  TEST_ASSERT_FALSE(monoAsleep);
  TEST_ASSERT_TRUE(rgbAsleep);
}
