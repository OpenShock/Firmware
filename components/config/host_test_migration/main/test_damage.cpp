// Flash that does not hold what was written to it: the hub must come up, and must not give up the copy that is intact.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "hub.h"
#include "legacy_fixtures.h"

#include "config/Store.h"

#include <nvs.h>

#include <cstdio>
#include <string>

using namespace OpenShock;
using namespace ConfigTest;

namespace {
  uint32_t s_random = 0x9E3779B9;
  uint32_t Random(uint32_t below)
  {
    s_random ^= s_random << 13;
    s_random ^= s_random >> 17;
    s_random ^= s_random << 5;
    return s_random % below;
  }

  Flash::Image Garbage(std::size_t size)
  {
    Flash::Image image(size);
    for (auto& byte : image) byte = static_cast<uint8_t>(Random(256));
    return image;
  }
}  // namespace

TEST_CASE("A cfg partition full of garbage takes the config from the shared nvs", "[config][migration][corrupt]")
{
  const Full expected = MakeSampleConfig();
  Hub::Erase();
  TEST_ASSERT_TRUE(Hub::SaveOn1x(Serialize(expected)));
  Hub::Boot();
  Hub::PowerDown();
  Flash::retyped           = true;
  const Flash::State start = Flash::Save();
  for (int round = 0; round < 200; ++round) {
    Hub::PowerDown();
    Flash::Restore(start);
    Flash::Image cfg = Garbage(Flash::Config()->size);
    // Whole sectors of it erased, as an erase that was cut short leaves them
    for (std::size_t sector = 0; sector < 3; ++sector) {
      if (Random(3) == 0) std::fill_n(cfg.begin() + sector * 4096, 4096, 0xFF);
    }
    Flash::Write(Flash::Config(), cfg);
    char context[32];
    snprintf(context, sizeof(context), "round %d", round);
    Hub::FinishMigration(expected, context);
  }
}

TEST_CASE("Damage to the 1.x partition gives a config 1.x saved, or leaves it alone", "[config][migration][corrupt]")
{
  // littlefs' metadata has checksums: a commit that does not check out is as if it had not been made
  Full config = MakeSampleConfig();
  config.wifi.credentialsList.resize(1);
  const std::string defaults = Full().ToJSON();
  std::vector<std::string> saved {defaults};
  Hub::Erase();
  for (int i = 0; i < 5; ++i) {
    config.backend.authToken = "tok-" + std::to_string(i);
    const Hub::File file     = Serialize(config);
    TEST_ASSERT_LESS_THAN_size_t(512, file.size());
    TEST_ASSERT_TRUE(Hub::SaveOn1x(file));
    saved.push_back(Hub::Decoded(file));
  }
  const Flash::State start = Flash::Save();

  int kept = 0, lost = 0;
  for (int round = 0; round < 1500; ++round) {
    Hub::PowerDown();
    Flash::State damaged = start;
    for (uint32_t bits = 1 + Random(3); bits-- > 0;) {
      damaged.config[Random(2 * 4096)] ^= static_cast<uint8_t>(1 << Random(8));
    }
    Flash::Restore(damaged);
    Hub::Boot();
    const std::string running = Hub::Running();
    char context[32];
    snprintf(context, sizeof(context), "round %d", round);
    TEST_ASSERT_TRUE_MESSAGE(std::find(saved.begin(), saved.end(), running) != saved.end(), context);
    TEST_ASSERT_TRUE_MESSAGE(damaged.config == Flash::Read(Flash::Config()), context);
    if (Config::StorageLabel() == nullptr) {
      TEST_ASSERT_FALSE_MESSAGE(Hub::MigrateTable(), context);
      ++lost;
    } else {
      kept += running == saved.back();
    }
  }
  printf("%d of 1500 damaged partitions still gave the last config, %d were left alone\n", kept, lost);
}

TEST_CASE("A token whose domain is lost is not sent to the default one, and linking again lasts", "[config][migration][corrupt]")
{
  Hub::Erase();
  TEST_ASSERT_TRUE(Hub::SaveOn1x(Serialize(MakeSampleConfig())));
  Hub::Boot();
  Hub::FinishMigration(MakeSampleConfig(), "setup");
  nvs_handle_t handle;
  TEST_ASSERT_EQUAL(ESP_OK, nvs_open_from_partition("cfg", "backend", NVS_READWRITE, &handle));
  TEST_ASSERT_EQUAL(ESP_OK, nvs_erase_key(handle, "domain"));
  nvs_close(handle);

  Hub::Boot();
  TEST_ASSERT_EQUAL_STRING(Full().backend.domain.c_str(), Config::GetBackendDomain().c_str());
  TEST_ASSERT_FALSE(Config::HasBackendAuthToken());

  TEST_ASSERT_TRUE(Config::SetBackendAuthToken("linked-again"));
  Hub::Boot();
  TEST_ASSERT_EQUAL_STRING(Full().backend.domain.c_str(), Config::GetBackendDomain().c_str());
  TEST_ASSERT_EQUAL_STRING("linked-again", Config::GetBackendAuthToken().c_str());
}

TEST_CASE("Damage to either NVS store never crashes a boot or a migration", "[config][migration][corrupt]")
{
  for (const bool migrated : {false, true}) {
    Hub::Erase();
    TEST_ASSERT_TRUE(Hub::SaveOn1x(Serialize(MakeSampleConfig())));
    Hub::Boot();
    if (migrated) Hub::FinishMigration(MakeSampleConfig(), "setup");
    Hub::PowerDown();
    const Flash::State start = Flash::Save();
    for (int round = 0; round < 1500; ++round) {
      Hub::PowerDown();
      Flash::State damaged = start;
      Flash::Image& image  = migrated ? damaged.config : damaged.shared;
      for (uint32_t bits = 1 + Random(4); bits-- > 0;) {
        image[Random(2 * 4096)] ^= static_cast<uint8_t>(1 << Random(8));
      }
      Flash::Restore(damaged);
      for (int boot = 0; boot < 3; ++boot) {
        Hub::Boot();
        // A token is only ever used with the domain it was issued by
        const auto backend = Config::GetBackendConfig();
        TEST_ASSERT_TRUE(backend.authToken.empty() || backend == MakeSampleConfig().backend);
        if (!Flash::retyped) (void)Hub::MigrateTable();
      }
    }
  }
}
