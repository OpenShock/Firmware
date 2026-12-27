// The E-Stop as it is stored: the latch, which lives in the estop section's namespace but outside its value, and a saved
// pin that can no longer be picked.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "config_test_helpers.h"
#include "faults.h"

#include "config/Section.h"
#include "SimpleMutex.h"

#include <string>

using namespace OpenShock;
using namespace ConfigTest;
namespace Keys = ConfigTest::Keys;
namespace Nvs  = OpenShock::Config::Nvs;
using Config::LatchLoad;
using Config::LatchSave;

TEST_CASE("A hub whose E-Stop was never active is not latched", "[config][estop]")
{
  InitDefault();
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == LatchLoad::Released);
  InitWith(MakeSampleConfig());
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == LatchLoad::Released);
}

TEST_CASE("The E-Stop latch survives a restart until it is released", "[config][estop]")
{
  InitWith(MakeSampleConfig());
  TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == LatchSave::Saved);
  Reload();
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == LatchLoad::Latched);
  AssertConfigEqual(MakeSampleConfig(), Snapshot());

  TEST_ASSERT_TRUE(Config::SaveEStopLatched(false) == LatchSave::Saved);
  Reload();
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == LatchLoad::Released);
}

TEST_CASE("Saving settings keeps the E-Stop latch, and jsonconfig never shows it", "[config][estop]")
{
  InitWith(MakeSampleConfig());
  TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == LatchSave::Saved);
  TEST_ASSERT_TRUE(Config::SetEStopEnabled(false));
  TEST_ASSERT_TRUE(Config::SetEStopEnabled(true));
  TEST_ASSERT_TRUE(Config::SaveFromJSON(Config::GetAsJSON(true)));
  TEST_ASSERT_TRUE(Config::SaveFromJSON("{}"));
  Reload();
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == LatchLoad::Latched);
  TEST_ASSERT_TRUE(Config::GetAsJSON(true).find("\"latched\"") == std::string::npos);
}

TEST_CASE("A factory reset releases the E-Stop latch", "[config][estop]")
{
  InitWith(MakeSampleConfig());
  TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == LatchSave::Saved);
  Config::FactoryReset();
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == LatchLoad::Released);
}

TEST_CASE("Saving the E-Stop latch does not wait for another config writer", "[config][estop]")
{
  InitWith(MakeSampleConfig());
  {
    // A plain mutex: taking it again fails for its holder as it would for the E-Stop task
    ScopedLock lock(&Config::Internal::WriteLock());
    TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == LatchSave::Busy);
  }
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == LatchLoad::Released);
}

TEST_CASE("An E-Stop latch that can't be read is not taken for released", "[config][estop]")
{
  InitWith(MakeSampleConfig());
  Faults::nvsOpen = {.where = "cfg", .count = 1};
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == LatchLoad::Released);  // One failure is read again
  Faults::nvsOpen = {.where = "cfg", .count = Faults::kAlways};
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == LatchLoad::Unreadable);
  TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == LatchSave::Failed);
  Faults::nvsOpen = {};

  Faults::nvsSet = {.where = Keys::Estop::kLatched, .count = 1};
  TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == LatchSave::Failed);
  TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == LatchSave::Saved);
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == LatchLoad::Latched);
}

TEST_CASE("Without a store the E-Stop latch is unknown and never reported as saved", "[config][estop]")
{
  WipeStore();
  Faults::nvsOpen = {.count = Faults::kAlways};
  Reload();
  TEST_ASSERT_NULL(Config::StorageLabel());
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == LatchLoad::Unreadable);
  TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == LatchSave::Failed);
  Faults::nvsOpen = {};
}

// GPIO10 and GPIO12 on the test board's chip (ESP32); 1.1 to 1.6 accepted both for the E-Stop
TEST_CASE("An E-Stop saved on a pin that is no longer offered stays enabled", "[config][estop]")
{
  for (int pin : {10, 12}) {
    const auto gpio      = static_cast<gpio_num_t>(pin);
    Full config          = MakeSampleConfig();
    config.estop.enabled = true;
    config.estop.gpioPin = gpio;
    InitWith(config);
    TEST_ASSERT_TRUE(Config::GetEStopEnabled());
    TEST_ASSERT_EQUAL_INT(pin, Config::GetEStopGpioPin());

    // Every way back in: jsonconfig, and saving either setting again
    TEST_ASSERT_TRUE(Config::SaveFromJSON(Config::GetAsJSON(true)));
    TEST_ASSERT_TRUE(Config::SetEStopGpioPin(gpio));
    TEST_ASSERT_TRUE(Config::SetEStopEnabled(true));
    Reload();
    TEST_ASSERT_TRUE(Config::GetEStopEnabled());
    TEST_ASSERT_EQUAL_INT(pin, Config::GetEStopGpioPin());
  }
}
