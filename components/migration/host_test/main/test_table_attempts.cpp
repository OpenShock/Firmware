#include "unity.h"

#include "config/Nvs.h"
#include "TableAttempts.h"

#include <nvs_flash.h>

using namespace OpenShock;
namespace Attempts = OpenShock::Migration::TableAttempts;
using Step         = Attempts::Step;

static void FreshNvs()
{
  nvs_flash_deinit();
  TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_erase());
  TEST_ASSERT_TRUE(Config::Nvs::InitPartition("nvs", false));
}

TEST_CASE("Tries wait longer each time and run out", "[migration]")
{
  TEST_ASSERT_TRUE(Attempts::UptimeBeforeNext(0) == 0);
  TEST_ASSERT_TRUE(Attempts::UptimeBeforeNext(1) < Attempts::UptimeBeforeNext(2));
  TEST_ASSERT_FALSE(Attempts::UptimeBeforeNext(Attempts::kMax).has_value());
  TEST_ASSERT_FALSE(Attempts::UptimeBeforeNext(255).has_value());
}

TEST_CASE("Tries are counted per step across restarts, for one firmware", "[migration]")
{
  FreshNvs();
  TEST_ASSERT_TRUE(Attempts::Made(Step::Www, "2.0.0") == 0);
  TEST_ASSERT_TRUE(Attempts::Record(Step::Config, 1, "2.0.0"));
  TEST_ASSERT_TRUE(Attempts::Record(Step::Www, 3, "2.0.0"));

  nvs_flash_deinit();
  TEST_ASSERT_TRUE(Config::Nvs::InitPartition("nvs", false));
  TEST_ASSERT_TRUE(Attempts::Made(Step::Config, "2.0.0") == 1);
  TEST_ASSERT_TRUE(Attempts::Made(Step::Www, "2.0.0") == 3);

  // Another firmware starts over, for both steps
  TEST_ASSERT_TRUE(Attempts::Made(Step::Www, "2.0.1") == 0);
  TEST_ASSERT_TRUE(Attempts::Record(Step::Config, 1, "2.0.1"));
  TEST_ASSERT_TRUE(Attempts::Made(Step::Www, "2.0.1") == 0);

  Attempts::Clear();
  TEST_ASSERT_TRUE(Attempts::Made(Step::Config, "2.0.1") == 0);
}

TEST_CASE("A count that cannot be read or kept is not taken for zero", "[migration]")
{
  FreshNvs();
  nvs_flash_deinit();
  TEST_ASSERT_FALSE(Attempts::Made(Step::Www, "2.0.0").has_value());
  TEST_ASSERT_FALSE(Attempts::Record(Step::Www, 1, "2.0.0"));
  TEST_ASSERT_TRUE(Config::Nvs::InitPartition("nvs", false));
}
