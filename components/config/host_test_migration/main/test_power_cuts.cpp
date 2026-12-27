// The power goes, or a write fails, at every single flash operation on the way from the 1.x file into cfg, in the middle
// of a factory reset and in the middle of a settings change.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "hub.h"
#include "legacy_fixtures.h"

#include "config/Store.h"

#include <cstdio>
#include <set>
#include <string>
#include <vector>

using namespace OpenShock;
using namespace ConfigTest;

namespace {
  constexpr Flash::Tear kTears[] = {Flash::Tear::None, Flash::Tear::Half, Flash::Tear::Done};

  Hub::File Sized(std::size_t networks)
  {
    Full config = MakeSampleConfig();
    config.wifi.credentialsList.clear();
    for (std::size_t i = 1; i <= networks; ++i) {
      std::string ssid = "net-" + std::to_string(i) + "-";
      ssid.resize(32, 's');
      config.wifi.credentialsList.emplace_back(static_cast<uint8_t>(i), ssid, std::string(63, static_cast<char>('a' + i % 26)), WIFI_AUTH_WPA2_PSK);
    }
    return Serialize(config);
  }

  Full Decode(const Hub::File& file)
  {
    Full config;
    TEST_ASSERT_TRUE(Deserialize(file.data(), file.size(), config));
    config.otaUpdate.Normalize();
    return config;
  }

  // A hub 1.x saved to more than once, so littlefs still has older files in its log
  void UsedHub(const Hub::File& file)
  {
    Hub::Erase();
    Hub::FillSharedNvsOn1x();
    Full older                 = MakeSampleConfig();
    older.backend.authToken    = "token-before-last";
    const Hub::File olderBytes = Serialize(older);
    for (int i = 0; i < 6; ++i) {
      TEST_ASSERT_TRUE(Hub::SaveOn1x(olderBytes));
    }
    TEST_ASSERT_TRUE(Hub::SaveOn1x(file));
    TEST_ASSERT_TRUE(Hub::FileOn1x() == file);
  }

  // Nothing the 1.x hub kept is left outside of the config it now runs
  void AssertNoOldSecrets(const char* context)
  {
    TEST_ASSERT_FALSE_MESSAGE(Flash::Holds(Flash::Config(), "token-before-last"), context);
    for (const char* secret : {"token-before-last", "tok_0123456789abcdef", "hunter22", Hub::kDriverSecret}) {
      TEST_ASSERT_FALSE_MESSAGE(Flash::Holds(Flash::Shared(), secret), context);
    }
  }

  // Runs `run` from `start` with the power cut in every operation, in every way, until it gets through uncut.
  // `run` powers the hub on again itself. Returns how many operations there were.
  template<typename Fn>
  int CutEverywhere(const Flash::State& start, Fn&& run)
  {
    int operation = 1;
    for (bool hit = true; hit; ++operation) {
      for (const Flash::Tear tear : kTears) {
        Hub::PowerDown();
        Flash::Restore(start);
        Flash::CutPowerAt(operation, tear);
        char context[64];
        snprintf(context, sizeof(context), "power cut in operation %d (%d)", operation, static_cast<int>(tear));
        run(context);
        hit = Flash::WasHit();
      }
    }
    Flash::PowerOn();  // the last one is still armed
    return operation - 2;
  }
}  // namespace

TEST_CASE("Every 1.x config generation goes through real flash into cfg", "[config][migration][legacy]")
{
  struct Case {
    const char* version;
    std::span<const uint8_t> file;
    bool keepAlive, estop, authMode;
  };
  const Case cases[] = {
    {                "1.1.x",             Legacy::kV112Config,  true, false, false},
    {         "1.2.0, 1.3.0",             Legacy::kV130Config,  true, false, false},
    {                "1.4.0",             Legacy::kV140Config,  true,  true, false},
    {                "1.5.x",             Legacy::kV152Config,  true,  true, false},
    {"1.5.x, keep-alive off", Legacy::kV152ConfigKeepAliveOff, false,  true, false},
    {           "1.6.0-rc.1",          Legacy::kDevelopConfig, false,  true,  true},
    {                "1.6.0",             Legacy::kV160Config, false,  true,  true},
  };
  for (const Case& c : cases) {
    Full expected;
    expected.rf = Config::RFConfig(GPIO_NUM_15, c.keepAlive);
    Config::WiFiCredentials home(1, "HomeNet", "hunter22"), guest(2, "Guest", ""), office(3, "Office", "s3cret!");
    if (c.authMode) {
      home.authMode  = WIFI_AUTH_WPA2_PSK;
      home.bssid     = {0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc};
      guest.authMode = WIFI_AUTH_OPEN;
    }
    expected.wifi          = Config::WiFiConfig("MyHubAP", "my-hub", {home, guest, office});
    expected.captivePortal = Config::CaptivePortalConfig(true);
    expected.backend       = Config::BackendConfig("api.example.org", "tok_0123456789abcdef");
    expected.serialInput   = Config::SerialInputConfig(false);
    expected.otaUpdate     = Config::OtaUpdateConfig(false, "fw.example.org", OtaUpdateChannel::Beta, true, true, 120, false, true, 4242, OtaUpdateStep::Validating);
    if (c.estop) {
      expected.estop = Config::EStopConfig(true, GPIO_NUM_13);  // before 1.4.0: the board's
    }

    UsedHub(Hub::File(c.file.begin(), c.file.end()));
    Hub::Boot();
    TEST_ASSERT_EQUAL_STRING_MESSAGE("nvs", Config::StorageLabel(), c.version);
    AssertConfigEqual(expected, Snapshot());
    Hub::FinishMigration(expected, c.version);
    AssertConfigEqual(expected, Snapshot());
    AssertNoOldSecrets(c.version);
  }
}

TEST_CASE("A power cut in any flash operation of the migration loses nothing", "[config][migration][power]")
{
  const Hub::File small(Legacy::kV160Config, Legacy::kV160Config + sizeof(Legacy::kV160Config));
  for (const Hub::File& file : {small, Sized(8)}) {  // in littlefs' metadata, and in a block of its own
    UsedHub(file);
    const Flash::State start = Flash::Save();
    const Full expected      = Decode(file);
    const int operations     = CutEverywhere(start, [&](const char* context) {
      Hub::FinishMigration(expected, context);
      AssertNoOldSecrets(context);
    });
    printf("%zu-byte file: %d flash operations cut\n", file.size(), operations);
    TEST_ASSERT_GREATER_THAN_INT(100, operations);
  }
}

TEST_CASE("Power that keeps going away only delays the migration", "[config][migration][power]")
{
  const Hub::File file(Legacy::kV160Config, Legacy::kV160Config + sizeof(Legacy::kV160Config));
  UsedHub(file);
  const Flash::State start = Flash::Save();
  const Full expected      = Decode(file);

  uint32_t random = 0x2F6E2B1;
  auto next       = [&](uint32_t below) {
    random ^= random << 13;
    random ^= random >> 17;
    random ^= random << 5;
    return random % below;
  };
  for (int round = 0; round < 60; ++round) {
    Hub::PowerDown();
    Flash::Restore(start);
    char context[48];
    snprintf(context, sizeof(context), "round %d", round);
    for (int boot = 0; boot < 25; ++boot) {
      Flash::CutPowerAt(1 + static_cast<int>(next(90)), kTears[next(3)]);
      Hub::PowerDown();
      Config::Init();
      if (!Flash::PowerIsOff()) {
        TEST_ASSERT_EQUAL_STRING_MESSAGE(expected.ToJSON().c_str(), Hub::Running().c_str(), context);
        if (!Flash::retyped) (void)Hub::MigrateTable();
      }
    }
    Hub::FinishMigration(expected, context);
    AssertNoOldSecrets(context);
  }
}

TEST_CASE("A failed flash operation anywhere in the migration loses nothing", "[config][migration][power]")
{
  const Hub::File file(Legacy::kV160Config, Legacy::kV160Config + sizeof(Legacy::kV160Config));
  UsedHub(file);
  const Flash::State start = Flash::Save();
  const Full expected      = Decode(file);
  for (int count : {1, 2, 3, 4, 40}) {
    int operation = 1;
    for (bool hit = true; hit; ++operation) {
      Hub::PowerDown();
      Flash::Restore(start);
      Flash::FailAt(operation, count);
      char context[64];
      snprintf(context, sizeof(context), "%d operations from %d on failed", count, operation);
      Hub::FinishMigration(expected, context);
      hit = Flash::WasHit();
      // The copy left in the shared nvs goes on the first boot that can erase it
      Flash::PowerOn();
      Hub::Boot();
      TEST_ASSERT_EQUAL_STRING_MESSAGE(expected.ToJSON().c_str(), Hub::Running().c_str(), context);
      AssertNoOldSecrets(context);
    }
  }
}

TEST_CASE("The largest 1.x file migrates, whatever the power does", "[config][migration][power]")
{
  std::size_t networks = 1;
  while (Sized(networks + 1).size() < 4096) ++networks;  // what 1.x could store and load
  const Hub::File file = Sized(networks);
  Hub::Erase();
  Hub::FillSharedNvsOn1x();
  TEST_ASSERT_TRUE(Hub::SaveOn1x(file));
  const Flash::State start = Flash::Save();
  const Full expected      = Decode(file);
  TEST_ASSERT_EQUAL_size_t(networks, expected.wifi.credentialsList.size());
  printf("%zu networks, %zu bytes\n", networks, file.size());

  Hub::FinishMigration(expected, "no cut");
  bool hit = true;
  for (int operation = 1; hit; operation += 7) {
    Hub::PowerDown();
    Flash::Restore(start);
    Flash::CutPowerAt(operation, kTears[operation % 3]);
    char context[48];
    snprintf(context, sizeof(context), "power cut in operation %d", operation);
    Hub::FinishMigration(expected, context);
    hit = Flash::WasHit();
  }
}

// ---------------------------------------------------------------------------
// Factory reset
// ---------------------------------------------------------------------------

TEST_CASE("A factory reset cut short never brings back settings older than the last ones", "[config][migration][power]")
{
  const Hub::File small(Legacy::kV160Config, Legacy::kV160Config + sizeof(Legacy::kV160Config));
  const std::string defaults = Full().ToJSON();
  for (const Hub::File& file : {small, Sized(8)}) {
    // Before the table rewrite: a copy in the shared nvs, edited since, and the file. After it: cfg alone.
    for (const bool retyped : {false, true}) {
      UsedHub(file);
      if (retyped) {
        Hub::FinishMigration(Decode(file), "setup");
      } else {
        Hub::Boot();
      }
      TEST_ASSERT_TRUE(Config::SetWiFiHostname("edited"));
      const std::string before = Hub::Running();
      const std::string onFile = Hub::Decoded(file);
      Hub::PowerDown();
      const Flash::State start = Flash::Save();

      bool sawBefore = false, sawDefaults = false;
      CutEverywhere(start, [&](const char* context) {
        Flash::State armed = start;
        // Up and running before the cut is armed: a settled hub's boot writes nothing
        Config::Init();
        TEST_ASSERT_FALSE_MESSAGE(Flash::PowerIsOff(), context);
        const bool done = Config::FactoryReset();
        TEST_ASSERT_EQUAL_MESSAGE(!Flash::PowerIsOff(), done, context);

        Hub::Boot();
        TEST_ASSERT_NOT_NULL_MESSAGE(Config::StorageLabel(), context);
        const std::string after = Hub::Running();
        TEST_ASSERT_TRUE_MESSAGE(after == defaults || after == before || (!retyped && after == onFile), context);
        sawBefore |= after != defaults;
        sawDefaults |= after == defaults;
        if (done) TEST_ASSERT_TRUE_MESSAGE(after == defaults, context);

        // Whichever it is, it lasts, and the hub can still migrate
        Full settled = Snapshot();
        Hub::FinishMigration(settled, context);
        TEST_ASSERT_FALSE_MESSAGE(Flash::Holds(Flash::Config(), "token-before-last"), context);
        if (after == defaults) {
          for (const char* secret : {"tok_0123456789abcdef", "hunter22"}) {
            TEST_ASSERT_FALSE_MESSAGE(Flash::Holds(Flash::Shared(), secret) || Flash::Holds(Flash::Config(), secret), context);
          }
        }
      });
      TEST_ASSERT_TRUE(sawBefore && sawDefaults);
    }
  }
}

// ---------------------------------------------------------------------------
// Settings changes
// ---------------------------------------------------------------------------

TEST_CASE("A settings change cut short is made or not made, and touches nothing else", "[config][migration][power]")
{
  using Change                                   = bool (*)();
  const std::pair<const char*, Change> changes[] = {
    {         "token",                                                       [] { return Config::SetBackendAuthToken("tok_new"); }},
    {      "add wifi",                   [] { return Config::AddWiFiCredentials("New", "new-password", WIFI_AUTH_WPA2_PSK) != 0; }},
    {   "change wifi", [] { return Config::AddWiFiCredentials("HomeNet", "a much longer password now", WIFI_AUTH_WPA2_PSK) != 0; }},
    {   "forget wifi",                                                             [] { return Config::RemoveWiFiCredentials(2); }},
    {        "tx pin",                                                        [] { return Config::SetRFConfigTxPin(GPIO_NUM_26); }},
    {    "keep-alive",                                                    [] { return Config::SetRFConfigKeepAliveEnabled(true); }},
    {      "hostname",                                                             [] { return Config::SetWiFiHostname("other"); }},
    {    "e-stop pin",                                                         [] { return Config::SetEStopGpioPin(GPIO_NUM_14); }},
    {"backend domain",                                                [] { return Config::SetBackendDomain("other.example.org"); }},
  };
  for (const bool migrated : {false, true}) {
    const Hub::File file = Serialize(MakeSampleConfig());
    UsedHub(file);
    if (migrated) {
      Hub::FinishMigration(Decode(file), "setup");
    } else {
      Hub::Boot();
    }
    const std::string before = Hub::Running();
    Hub::PowerDown();
    const Flash::State start = Flash::Save();

    for (const auto& [name, change] : changes) {
      Flash::Restore(start);
      Hub::Boot();
      TEST_ASSERT_TRUE_MESSAGE(change(), name);
      Hub::Boot();  // networks are loaded in the order of their ids, not in the order they were added
      const std::string changed = Hub::Running();
      TEST_ASSERT_TRUE_MESSAGE(before != changed, name);

      const bool domain = std::string_view(name) == "backend domain";
      CutEverywhere(start, [&](const char* context) {
        Config::Init();
        TEST_ASSERT_FALSE_MESSAGE(Flash::PowerIsOff(), context);
        const bool made = change();
        Hub::Boot();
        const std::string after = Hub::Running();
        if (domain && after != before && after != changed) {
          // Two keys: the token goes first, so the hub may have to be linked again, but never with the other domain
          Full expected              = MakeSampleConfig();
          expected.backend.authToken = "";
          TEST_ASSERT_EQUAL_STRING_MESSAGE(expected.ToJSON().c_str(), after.c_str(), context);
          TEST_ASSERT_FALSE_MESSAGE(made, context);
          return;
        }
        const std::string all = std::string(name) + ", " + context + (made ? ", made: " : ", not made: ") + after;
        TEST_ASSERT_TRUE_MESSAGE(after == changed || (after == before && !made), all.c_str());
      });
    }
  }
}

TEST_CASE("A network forgotten after a change to it was cut short stays forgotten", "[config][migration][power]")
{
  UsedHub(Serialize(MakeSampleConfig()));
  Hub::Boot();
  const std::string ssid = MakeSampleConfig().wifi.credentialsList[0].ssid;
  const uint8_t id       = MakeSampleConfig().wifi.credentialsList[0].id;
  Hub::PowerDown();
  const Flash::State start = Flash::Save();
  CutEverywhere(start, [&](const char* context) {
    Config::Init();
    (void)Config::AddWiFiCredentials(ssid, "a much longer password now", WIFI_AUTH_WPA2_PSK);
    if (!Flash::PowerIsOff()) return;  // through, uncut
    Hub::Boot();
    TEST_ASSERT_TRUE_MESSAGE(Config::TryGetWiFiCredentialsByID(id).has_value(), context);
    TEST_ASSERT_TRUE_MESSAGE(Config::RemoveWiFiCredentials(id), context);
    Hub::Boot();
    TEST_ASSERT_FALSE_MESSAGE(Config::TryGetWiFiCredentialsByID(id).has_value(), context);
  });
}
