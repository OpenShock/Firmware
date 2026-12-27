// Back to 1.x and up again, for as long as the table is still the 1.x one: whichever firmware ran last has the settings.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "hub.h"
#include "legacy_fixtures.h"

#include "config/Store.h"

#include <esp_partition.h>
#include <nvs_flash.h>

#include <algorithm>
#include <cstdio>
#include <string>

using namespace OpenShock;
using namespace ConfigTest;

namespace {
  Full Decode(const Hub::File& file)
  {
    Full config;
    TEST_ASSERT_TRUE(Deserialize(file.data(), file.size(), config));
    config.otaUpdate.Normalize();
    return config;
  }

  // The Arduino core reformats a shared nvs it cannot open
  void EraseSharedNvs()
  {
    Hub::PowerDown();
    Flash::Write(Flash::Shared(), Flash::Image(Flash::Shared()->size, 0xFF));
  }

  constexpr Flash::Tear kTears[] = {Flash::Tear::None, Flash::Tear::Half, Flash::Tear::Done};
}  // namespace

TEST_CASE("Upgrades and rollbacks in turn keep the settings of whoever ran last", "[config][migration][rollback]")
{
  Hub::Erase();
  Hub::FillSharedNvsOn1x();
  Full config = MakeSampleConfig();
  for (int cycle = 0; cycle < 40; ++cycle) {
    char context[32];
    snprintf(context, sizeof(context), "cycle %d", cycle);

    // 1.x: links again, saves a few networks, and records the update it installs
    Hub::PowerDown();
    config.backend.authToken    = "tok-1x-" + std::to_string(cycle);
    config.rf                   = Config::RFConfig(cycle % 2 ? GPIO_NUM_25 : GPIO_NUM_26, cycle % 3 == 0);
    config.wifi.hostname        = "hub-" + std::to_string(cycle);
    config.otaUpdate.updateId   = cycle;
    config.otaUpdate.updateStep = OtaUpdateStep::Updating;
    TEST_ASSERT_TRUE_MESSAGE(Hub::SaveOn1x(Serialize(config)), context);
    config.otaUpdate.updateStep = OtaUpdateStep::Updated;
    TEST_ASSERT_TRUE_MESSAGE(Hub::SaveOn1x(Serialize(config)), context);
    if (cycle % 5 == 4) EraseSharedNvs();

    // This firmware: imports that, and keeps its own changes over restarts
    Hub::Boot();
    TEST_ASSERT_EQUAL_STRING_MESSAGE(config.ToJSON().c_str(), Hub::Running().c_str(), context);
    TEST_ASSERT_TRUE(Config::SetOtaUpdateStep(OtaUpdateStep::Validated));
    TEST_ASSERT_TRUE(Config::SetBackendAuthToken("tok-2x"));
    TEST_ASSERT_NOT_EQUAL(0, Config::AddWiFiCredentials("Only-2x", "password", WIFI_AUTH_WPA2_PSK));
    Full edited = Snapshot();
    std::ranges::sort(edited.wifi.credentialsList, {}, &Config::WiFiCredentials::id);  // as they are loaded
    Hub::Boot();
    TEST_ASSERT_EQUAL_STRING_MESSAGE(edited.ToJSON().c_str(), Hub::Running().c_str(), context);

    // 1.x finds its own file, untouched
    Hub::PowerDown();
    TEST_ASSERT_TRUE_MESSAGE(Hub::FileOn1x() == Serialize(config), context);
  }
  Hub::Boot();
  Hub::FinishMigration(Snapshot(), "after the cycles");
  TEST_ASSERT_EQUAL_STRING("tok-2x", Config::GetBackendAuthToken().c_str());
}

TEST_CASE("A power cut anywhere in the import after a rollback leaves the 1.x settings", "[config][migration][rollback][power]")
{
  const Hub::File first(Legacy::kV152Config, Legacy::kV152Config + sizeof(Legacy::kV152Config));
  Full edited                             = Decode(first);
  edited.wifi.credentialsList[0].password = "changed-on-1x";
  edited.wifi.credentialsList.pop_back();
  edited.backend.authToken = "relinked-on-1x";
  edited.rf                = Config::RFConfig(GPIO_NUM_26, false);
  const Hub::File second   = Serialize(edited);

  Hub::Erase();
  Hub::FillSharedNvsOn1x();
  TEST_ASSERT_TRUE(Hub::SaveOn1x(first));
  Hub::Boot();
  TEST_ASSERT_NOT_EQUAL(0, Config::AddWiFiCredentials("Only-2x", "password", WIFI_AUTH_WPA2_PSK));
  Hub::PowerDown();
  TEST_ASSERT_TRUE(Hub::SaveOn1x(second));
  const Flash::State start = Flash::Save();

  bool hit = true;
  for (int operation = 1; hit; ++operation) {
    for (const Flash::Tear tear : kTears) {
      char context[64];
      snprintf(context, sizeof(context), "power cut in operation %d (%d)", operation, static_cast<int>(tear));
      Hub::PowerDown();
      Flash::Restore(start);
      Flash::CutPowerAt(operation, tear);
      Hub::FinishMigration(edited, context);
      hit = Flash::WasHit();
      for (const char* secret : {"hunter22", "changed-on-1x", "relinked-on-1x"}) {
        TEST_ASSERT_FALSE_MESSAGE(Flash::Holds(Flash::Shared(), secret), context);
      }
    }
  }
}

TEST_CASE("A hub reset on this firmware and set up again on 1.x is imported", "[config][migration][rollback]")
{
  Hub::Erase();
  TEST_ASSERT_TRUE(Hub::SaveOn1x(Serialize(MakeSampleConfig())));
  Hub::Boot();
  TEST_ASSERT_TRUE(Config::FactoryReset());
  Hub::Boot();
  TEST_ASSERT_EQUAL_STRING(Full().ToJSON().c_str(), Hub::Running().c_str());

  Hub::PowerDown();
  TEST_ASSERT_TRUE(Hub::FileOn1x().empty());
  Full again              = MakeSampleConfig();
  again.backend.authToken = "set-up-again";
  TEST_ASSERT_TRUE(Hub::SaveOn1x(Serialize(again)));
  Hub::FinishMigration(again, "set up again");
}

TEST_CASE("Settings made on 1.x after a reset are kept when their partition stops reading", "[config][migration][rollback][corrupt]")
{
  Hub::Erase();
  TEST_ASSERT_TRUE(Hub::SaveOn1x(Serialize(MakeSampleConfig())));
  Hub::Boot();
  TEST_ASSERT_TRUE(Config::FactoryReset());
  Hub::PowerDown();
  Full again              = MakeSampleConfig();
  again.backend.authToken = "set-up-again";
  TEST_ASSERT_TRUE(Hub::SaveOn1x(Serialize(again)));

  // Neither superblock checks out any more, though the settings are still in there
  const Flash::Image intact = Flash::Read(Flash::Config());
  Flash::Image damaged      = intact;
  damaged[8] ^= 1;
  damaged[4096 + 8] ^= 1;
  Flash::Write(Flash::Config(), damaged);
  Hub::Boot();
  TEST_ASSERT_FALSE(Hub::MigrateTable());
  TEST_ASSERT_TRUE(damaged == Flash::Read(Flash::Config()));

  Hub::PowerDown();
  Flash::Write(Flash::Config(), intact);
  Hub::FinishMigration(again, "it reads again");
}

TEST_CASE("Before the table rewrite nothing writes to the 1.x partition", "[config][migration][rollback]")
{
  Hub::Erase();
  TEST_ASSERT_TRUE(Hub::SaveOn1x(Serialize(MakeSampleConfig())));
  const Flash::Image partition = Flash::Read(Flash::Config());
  Hub::Boot();
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("edited"));
  TEST_ASSERT_TRUE(Config::SaveFromJSON("{}"));
  Hub::Boot();
  TEST_ASSERT_TRUE(partition == Flash::Read(Flash::Config()));
}
