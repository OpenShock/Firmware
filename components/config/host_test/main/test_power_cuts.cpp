// The power goes, or a write fails, at every single flash operation of a settings change and of a factory reset, on
// the real NVS; and what the migration firmware leaves in the store when that happened to it.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "config_test_helpers.h"
#include "flash.h"

#include <nvs_flash.h>

#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace OpenShock;
using namespace ConfigTest;
namespace Keys = ConfigTest::Keys;
namespace Nvs  = OpenShock::Config::Nvs;

namespace {
  constexpr const char* kSpare         = "spare";
  constexpr const char* kLonger        = "a much longer password now";
  constexpr const char* kDefaultDomain = CONFIG_OPENSHOCK_API_DOMAIN;

  void PowerDown()
  {
    nvs_flash_deinit_partition(Keys::kPartitionCfg);
    nvs_flash_deinit_partition(Keys::kPartitionShared);
  }

  void Boot()
  {
    PowerDown();
    Flash::PowerOn();
    TEST_ASSERT_TRUE(Nvs::InitPartition(Keys::kPartitionShared, false));
    Config::Init();
    TEST_ASSERT_EQUAL_STRING(Keys::kPartitionCfg, Config::StorageLabel());
  }

  void BootFrom(const Flash::State& state)
  {
    PowerDown();
    Flash::Restore(state);
    Boot();
  }

  std::string Running()
  {
    return Config::GetAsJSON(true);
  }

  // Runs `run` on a hub booted from `start`, with the power cut in every operation it makes, in every way, until it
  // gets through uncut. Returns how many operations there were.
  template<typename Fn>
  int CutEverywhere(const Flash::State& start, Fn&& run)
  {
    int operation = 1;
    for (bool hit = true; hit; ++operation) {
      for (const Flash::Tear tear : Flash::kTears) {
        BootFrom(start);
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

  // The same with `count` operations failing on a hub that stays up
  template<typename Fn>
  void FailEverywhere(const Flash::State& start, int count, Fn&& run)
  {
    bool hit = true;
    for (int operation = 1; hit; ++operation) {
      BootFrom(start);
      Flash::FailAt(operation, count);
      char context[64];
      snprintf(context, sizeof(context), "%d operations from %d on failed", count, operation);
      run(context);
      hit = Flash::WasHit();
    }
    Flash::PowerOn();
  }

  Flash::State StateOf(const Full& config)
  {
    InitWith(config);
    PowerDown();
    return Flash::Save();
  }

  using Change = bool (*)();

  bool PinGuest()
  {
    const uint8_t bssid[6] = {0x02, 0x01, 0x02, 0x03, 0x04, 0x05};
    return Config::PinWiFiCredentialsBSSID(2, bssid);
  }

  const std::pair<const char*, Change> kChanges[] = {
    {         "token",                                     [] { return Config::SetBackendAuthToken("tok_new"); }},
    {"backend domain",                              [] { return Config::SetBackendDomain("other.example.org"); }},
    {      "add wifi", [] { return Config::AddWiFiCredentials("New", "new-password", WIFI_AUTH_WPA2_PSK) != 0; }},
    {   "change wifi",    [] { return Config::AddWiFiCredentials("HomeNet", kLonger, WIFI_AUTH_WPA2_PSK) != 0; }},
    {      "pin wifi",                                                                                  PinGuest},
    {   "forget wifi",                                           [] { return Config::RemoveWiFiCredentials(2); }},
    {      "hostname",                                           [] { return Config::SetWiFiHostname("other"); }},
    {    "keep-alive",                                  [] { return Config::SetRFConfigKeepAliveEnabled(true); }},
  };

  bool HasKey(const char* ns, const char* key)
  {
    auto handle = Nvs::Handle::OpenForLoad(Keys::kPartitionCfg, ns);
    TEST_ASSERT_TRUE(handle.has_value());
    bool found = false;
    TEST_ASSERT_TRUE(handle->ForEachKey(NVS_TYPE_ANY, [&](const char* stored) { found |= std::string_view(stored) == key; }));
    return found;
  }

  void StoreWiFiBlob(const char* key, const std::vector<uint8_t>& blob)
  {
    auto wifi = Nvs::Handle::OpenForWrite(Keys::kPartitionCfg, Keys::Ns::kWifi);
    TEST_ASSERT_TRUE(wifi && wifi->SetBlob(key, blob) && wifi->Commit());
  }

  // What the migration firmware leaves when the power went while it replaced network 1: the new value under `spare`,
  // and the old one, or neither, under `1`
  void InitWithSpare(bool keyLost)
  {
    InitWith(MakeSampleConfig());
    StoreWiFiBlob(kSpare, Config::WiFiCredentials(1, "HomeNet", kLonger, WIFI_AUTH_WPA2_PSK).ToBlob());
    if (keyLost) {
      auto wifi = Nvs::Handle::OpenForWrite(Keys::kPartitionCfg, Keys::Ns::kWifi);
      TEST_ASSERT_TRUE(wifi && wifi->Erase("1") && wifi->Commit());
    }
    Boot();
  }

  std::string PasswordOf(uint8_t id)
  {
    const auto creds = Config::TryGetWiFiCredentialsByID(id);
    return creds ? creds->password : "(none)";
  }

  // A store whose token lost its domain
  void InitWithOrphanToken()
  {
    InitWith(MakeSampleConfig());
    {
      auto backend = Nvs::Handle::OpenForWrite(Keys::kPartitionCfg, Keys::Ns::kBackend);
      TEST_ASSERT_TRUE(backend && backend->Erase(Keys::Backend::kDomain) && backend->Commit());
    }
    Boot();
  }
}  // namespace

// ---------------------------------------------------------------------------
// A token without a domain
// ---------------------------------------------------------------------------

TEST_CASE("A token whose domain is gone from flash is not used", "[config][power][backend]")
{
  InitWithOrphanToken();
  TEST_ASSERT_TRUE(Config::HasUsableStore());
  TEST_ASSERT_FALSE(Config::HasBackendAuthToken());
  TEST_ASSERT_EQUAL_STRING(kDefaultDomain, Config::GetBackendDomain().c_str());

  // The rest of the config is as it was
  Full expected    = MakeSampleConfig();
  expected.backend = Config::BackendConfig();
  AssertConfigEqual(expected, Snapshot());
}

TEST_CASE("No save binds a token without a domain to one, cut short or not", "[config][power][backend]")
{
  struct Save {
    const char* name;
    Change run;
    const char* domain;
    const char* token;
  };
  const Save saves[] = {
    {"default domain",                              [] { return Config::SetBackendDomain(kDefaultDomain); },      kDefaultDomain,        ""},
    {  "other domain",                         [] { return Config::SetBackendDomain("other.example.org"); }, "other.example.org",        ""},
    {         "token",                                [] { return Config::SetBackendAuthToken("tok_new"); },      kDefaultDomain, "tok_new"},
    {   "clear token",                                       [] { return Config::ClearBackendAuthToken(); },      kDefaultDomain,        ""},
    {          "both",            [] { return Config::SetBackendConfig({"other.example.org", "tok_new"}); }, "other.example.org", "tok_new"},
    {        "import", [] { return Config::SaveFromJSON(R"({"backend":{"domain":"other.example.org"}})"); }, "other.example.org",        ""},
  };
  InitWithOrphanToken();
  PowerDown();
  const Flash::State start = Flash::Save();
  for (const Save& save : saves) {
    const auto check = [&](const char* context, bool saved) {
      const std::string all               = std::string(save.name) + ", " + context;
      const Config::BackendConfig backend = Config::GetBackendConfig();
      TEST_ASSERT_TRUE_MESSAGE(backend.authToken.empty() || (backend.authToken == save.token && backend.domain == save.domain), all.c_str());
      if (saved) {
        TEST_ASSERT_EQUAL_STRING_MESSAGE(save.token, backend.authToken.c_str(), all.c_str());
        TEST_ASSERT_EQUAL_STRING_MESSAGE(save.domain, backend.domain.c_str(), all.c_str());
        TEST_ASSERT_FALSE_MESSAGE(RawFlashContains(Keys::kPartitionCfg, "tok_new") && save.token[0] == '\0', all.c_str());
        // Not only ignored: nothing is left that a domain stored later could be taken for
        auto stored = Nvs::Handle::OpenForLoad(Keys::kPartitionCfg, Keys::Ns::kBackend);
        std::string token;
        TEST_ASSERT_TRUE_MESSAGE(stored && stored->GetStr(Keys::Backend::kToken, token) != Nvs::Result::Error, all.c_str());
        TEST_ASSERT_EQUAL_STRING_MESSAGE(save.token, token.c_str(), all.c_str());
      }
    };
    const int operations = CutEverywhere(start, [&](const char* context) {
      const bool saved = save.run();
      Boot();
      check(context, saved);
      // Any later save, on whatever the cut left
      TEST_ASSERT_TRUE_MESSAGE(save.run(), context);
      Boot();
      check(context, true);
    });
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(0, operations, save.name);

    for (int count : {1, 2, 40}) {
      FailEverywhere(start, count, [&](const char* context) {
        (void)save.run();
        Flash::PowerOn();
        TEST_ASSERT_TRUE_MESSAGE(save.run(), context);
        Boot();
        check(context, true);
      });
    }
  }
}

TEST_CASE("Linking a hub stores the default domain with the token", "[config][power][backend]")
{
  InitDefault();
  TEST_ASSERT_TRUE(Config::ClearBackendAuthToken());
  TEST_ASSERT_TRUE(Config::SetBackendDomain(kDefaultDomain));
  TEST_ASSERT_FALSE(HasKey(Keys::Ns::kBackend, Keys::Backend::kDomain));  // a default alone is not stored

  TEST_ASSERT_TRUE(Config::SetBackendAuthToken("tok"));
  TEST_ASSERT_TRUE(HasKey(Keys::Ns::kBackend, Keys::Backend::kDomain));
  Boot();
  TEST_ASSERT_TRUE(Config::GetBackendConfig() == Config::BackendConfig(kDefaultDomain, "tok"));
}

// ---------------------------------------------------------------------------
// Settings changes
// ---------------------------------------------------------------------------

TEST_CASE("A settings change cut short is made or not made, and touches nothing else", "[config][power]")
{
  const Flash::State start = StateOf(MakeSampleConfig());
  Boot();
  const std::string before = Running();
  for (const auto& [name, change] : kChanges) {
    BootFrom(start);
    TEST_ASSERT_TRUE_MESSAGE(change(), name);
    Boot();  // networks are loaded in the order of their ids
    const std::string changed = Running();
    TEST_ASSERT_TRUE_MESSAGE(before != changed, name);

    const bool isDomain = std::string_view(name) == "backend domain";
    CutEverywhere(start, [&](const char* context) {
      const bool made = change();
      Boot();
      const std::string after = Running();
      const std::string all   = std::string(name) + ", " + context + (made ? ", made: " : ", not made: ") + after;
      if (isDomain && !made && after != before && after != changed) {
        // Two keys, the token first: the hub may have to be linked again, but never with the other domain
        Full expected              = MakeSampleConfig();
        expected.backend.authToken = "";
        AssertConfigEqual(expected, Snapshot());
        return;
      }
      TEST_ASSERT_TRUE_MESSAGE(after == changed || (after == before && !made), all.c_str());
    });
  }
}

TEST_CASE("A WiFi change cut short on a store with little free space loses nothing", "[config][power][wifi]")
{
  Full config = MakeSampleConfig();
  config.wifi.credentialsList.clear();
  for (int id = 1; id <= 28; ++id) {
    config.wifi.credentialsList.emplace_back(static_cast<uint8_t>(id), "net-" + std::to_string(id), std::string(63, static_cast<char>('a' + id % 26)), WIFI_AUTH_WPA2_PSK);
  }
  InitWith(config);
  for (int i = 0; i < 12; ++i) {  // each from a page a bit fuller than the last
    TEST_ASSERT_EQUAL_UINT8(5, Config::AddWiFiCredentials("net-5", std::string(63, static_cast<char>('A' + i)), WIFI_AUTH_WPA2_PSK));
    PowerDown();
    const Flash::State start = Flash::Save();
    Boot();
    const std::string before = Running();
    CutEverywhere(start, [&](const char* context) {
      const bool made = Config::AddWiFiCredentials("net-5", kLonger, WIFI_AUTH_WPA2_PSK) != 0;
      Boot();
      TEST_ASSERT_EQUAL_size_t_MESSAGE(28, Config::GetWiFiCredentials().size(), context);
      TEST_ASSERT_TRUE_MESSAGE(PasswordOf(5) == kLonger || (!made && Running() == before), context);
    });
    BootFrom(start);
  }
}

TEST_CASE("A saved network can still be changed when the spare does not fit", "[config][power][wifi]")
{
  // As full as it gets with room for one more network, and with room for two
  for (int spareRoom : {1, 2}) {
    InitDefault();
    int networks = 0;
    while (Config::AddWiFiCredentials("net-" + std::to_string(networks + 1), std::string(63, 'a'), WIFI_AUTH_WPA2_PSK) != 0) {
      ++networks;
    }
    TEST_ASSERT_GREATER_THAN_INT(30, networks);
    Boot();  // or the save after the failed one stores every setting, the ones left at their defaults too
    for (int i = 0; i < spareRoom; ++i) {
      TEST_ASSERT_TRUE(Config::RemoveWiFiCredentials(static_cast<uint8_t>(networks--)));
    }
    for (int i = 0; i < 20; ++i) {
      const std::string password(63, static_cast<char>('b' + i));
      const int id = 1 + i % networks;
      TEST_ASSERT_EQUAL_UINT8(id, Config::AddWiFiCredentials("net-" + std::to_string(id), password, WIFI_AUTH_WPA2_PSK));
      Boot();
      TEST_ASSERT_EQUAL_STRING(password.c_str(), PasswordOf(static_cast<uint8_t>(id)).c_str());
      TEST_ASSERT_EQUAL_size_t(networks, Config::GetWiFiCredentials().size());
      TEST_ASSERT_FALSE(HasKey(Keys::Ns::kWifi, kSpare));
    }
  }
}

// ---------------------------------------------------------------------------
// The spare
// ---------------------------------------------------------------------------

TEST_CASE("A network that only the spare still has is loaded and put back", "[config][power][wifi]")
{
  Full expected                             = MakeSampleConfig();
  expected.wifi.credentialsList[0].password = kLonger;
  expected.wifi.credentialsList[0].bssid    = {};
  InitWithSpare(true);
  AssertConfigEqual(expected, Snapshot());
  Boot();  // until something is saved, every boot uses it
  AssertConfigEqual(expected, Snapshot());

  // Any WiFi save, with the network itself unchanged
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("other"));
  expected.wifi.hostname = "other";
  TEST_ASSERT_FALSE(HasKey(Keys::Ns::kWifi, kSpare));
  TEST_ASSERT_TRUE(HasKey(Keys::Ns::kWifi, "1"));
  Boot();
  AssertConfigEqual(expected, Snapshot());
}

TEST_CASE("Putting a network back from the spare survives a power cut", "[config][power][wifi]")
{
  InitWithSpare(true);
  PowerDown();
  const Flash::State start = Flash::Save();
  const int operations     = CutEverywhere(start, [&](const char* context) {
    (void)Config::SetWiFiHostname("other");
    Boot();
    TEST_ASSERT_EQUAL_STRING_MESSAGE(kLonger, PasswordOf(1).c_str(), context);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(3, Config::GetWiFiCredentials().size(), context);
  });
  TEST_ASSERT_GREATER_THAN_INT(3, operations);
}

TEST_CASE("A spare next to the network it is a copy of is dropped", "[config][power][wifi]")
{
  InitWithSpare(false);
  AssertConfigEqual(MakeSampleConfig(), Snapshot());
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("my-hub"));  // no change, but a save
  TEST_ASSERT_FALSE(HasKey(Keys::Ns::kWifi, kSpare));
  Boot();
  AssertConfigEqual(MakeSampleConfig(), Snapshot());
}

TEST_CASE("The spare stands in for a stored network that does not decode", "[config][power][wifi]")
{
  InitWithSpare(false);
  StoreWiFiBlob("1", {1, 1, 3, 0});
  Boot();
  TEST_ASSERT_EQUAL_STRING(kLonger, PasswordOf(1).c_str());
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("other"));
  TEST_ASSERT_FALSE(HasKey(Keys::Ns::kWifi, kSpare));
  Boot();
  TEST_ASSERT_EQUAL_STRING(kLonger, PasswordOf(1).c_str());
}

TEST_CASE("A spare that does not decode, or whose network was added again, is ignored and dropped", "[config][power][wifi]")
{
  const std::vector<uint8_t> spares[] = {
    {9, 9, 9},
    Config::WiFiCredentials(9, "HomeNet", "stale password", WIFI_AUTH_WPA2_PSK).ToBlob(),
  };
  for (const auto& spare : spares) {
    InitWith(MakeSampleConfig());
    StoreWiFiBlob(kSpare, spare);
    Boot();
    TEST_ASSERT_TRUE(Config::HasUsableStore());
    AssertConfigEqual(MakeSampleConfig(), Snapshot());
    TEST_ASSERT_TRUE(Config::SetWiFiHostname("other"));
    TEST_ASSERT_FALSE(HasKey(Keys::Ns::kWifi, kSpare));
  }
}

TEST_CASE("A removed network never comes back from the spare, whenever the power goes", "[config][power][wifi]")
{
  const std::pair<const char*, Change> removals[] = {
    {"remove",                                [] { return Config::RemoveWiFiCredentials(1); }              },
    { "clear",                                                [] { return Config::ClearWiFiCredentials(); }},
    {   "set",
     [] {
    return Config::SetWiFiCredentials({
      {                                                                                              2,                                                                                              "Guest",                                                                                              "",                                                                                           WIFI_AUTH_OPEN}
                                                                                           });
                                                                                           }                                                                                                           },
    {"import", [] { return Config::SaveFromJSON(R"({"wifi":{"credentials":[{"id":2,"ssid":"Guest"}]}})"); }                                                                                                     },
  };
  for (const bool keyLost : {false, true}) {
    InitWithSpare(keyLost);
    const std::string kept = PasswordOf(1);
    PowerDown();
    const Flash::State start = Flash::Save();
    for (const auto& [name, remove] : removals) {
      CutEverywhere(start, [&](const char* context) {
        const bool removed    = remove();
        const std::string all = std::string(name) + ", " + context;
        Boot();
        const bool gone = !Config::TryGetWiFiCredentialsByID(1).has_value();
        TEST_ASSERT_TRUE_MESSAGE(gone || (!removed && PasswordOf(1) == kept), all.c_str());

        // Once gone it stays gone, through later saves and restarts
        if (!gone) TEST_ASSERT_TRUE_MESSAGE(remove(), all.c_str());
        TEST_ASSERT_TRUE_MESSAGE(Config::SetWiFiHostname("later"), all.c_str());
        Boot();
        TEST_ASSERT_FALSE_MESSAGE(Config::TryGetWiFiCredentialsByID(1).has_value(), all.c_str());
        TEST_ASSERT_FALSE_MESSAGE(HasKey(Keys::Ns::kWifi, kSpare), all.c_str());
      });
    }
  }
}

TEST_CASE("A network forgotten after a change to it was cut short stays forgotten", "[config][power][wifi]")
{
  const Flash::State start = StateOf(MakeSampleConfig());
  CutEverywhere(start, [&](const char* context) {
    (void)Config::AddWiFiCredentials("HomeNet", kLonger, WIFI_AUTH_WPA2_PSK);
    if (!Flash::PowerIsOff()) return;  // through, uncut
    Boot();
    TEST_ASSERT_TRUE_MESSAGE(Config::RemoveWiFiCredentials(1), context);
    Boot();
    TEST_ASSERT_FALSE_MESSAGE(Config::TryGetWiFiCredentialsByID(1).has_value(), context);
  });
}

// ---------------------------------------------------------------------------
// Failed operations: NVS gives up on the page until the partition is opened again
// ---------------------------------------------------------------------------

TEST_CASE("After a failed write the next saves still know what is stored", "[config][power]")
{
  const Flash::State start = StateOf(MakeSampleConfig());
  for (const auto& [name, change] : kChanges) {
    for (int count : {1, 3, 40}) {
      FailEverywhere(start, count, [&](const char* context) {
        const std::string all = std::string(name) + ", " + context;
        (void)change();
        Flash::PowerOn();
        TEST_ASSERT_TRUE_MESSAGE(Config::RemoveWiFiCredentials(1), all.c_str());
        TEST_ASSERT_TRUE_MESSAGE(Config::SetBackendConfig({"third.example.org", "tok_third"}), all.c_str());
        TEST_ASSERT_TRUE_MESSAGE(Config::HasUsableStore(), all.c_str());
        Boot();
        TEST_ASSERT_FALSE_MESSAGE(Config::TryGetWiFiCredentialsByID(1).has_value(), all.c_str());
        TEST_ASSERT_TRUE_MESSAGE(Config::TryGetWiFiCredentialsByID(7).has_value(), all.c_str());
        TEST_ASSERT_TRUE_MESSAGE(Config::GetBackendConfig() == Config::BackendConfig("third.example.org", "tok_third"), all.c_str());
        TEST_ASSERT_EQUAL_STRING_MESSAGE("MyHubAP", Config::GetWiFiAccessPointSSID().c_str(), all.c_str());
      });
    }
  }
}

TEST_CASE("Opening a store NVS has to repair never takes a failed write for missing settings", "[config][power]")
{
  // What a power cut leaves NVS to finish, which it does while it opens the partition
  const Flash::State start = StateOf(MakeSampleConfig());
  std::vector<Flash::State> torn;
  CutEverywhere(start, [&](const char*) {
    (void)Config::AddWiFiCredentials("HomeNet", kLonger, WIFI_AUTH_WPA2_PSK);
    PowerDown();
    torn.push_back(Flash::Save());
  });
  int hits = 0;
  for (const Flash::State& state : torn) {
    BootFrom(state);
    const std::string expected = Running();
    for (int count : {1, 2, 40}) {
      bool hit = true;
      for (int operation = 1; hit; ++operation) {
        PowerDown();
        Flash::Restore(state);
        Flash::FailAt(operation, count);
        Config::Init();
        hit = Flash::WasHit();
        hits += hit ? 1 : 0;
        if (Config::StorageLabel() != nullptr) {
          TEST_ASSERT_EQUAL_STRING(expected.c_str(), Running().c_str());
        } else {
          TEST_ASSERT_FALSE(Config::SetWiFiHostname("other"));
        }
        Boot();
        TEST_ASSERT_EQUAL_STRING(expected.c_str(), Running().c_str());
      }
    }
  }
  TEST_ASSERT_GREATER_THAN_INT(0, hits);
}

TEST_CASE("Settings on a page of the shared nvs that a write failed on are not taken for gone", "[config][power][usable]")
{
  InitDefault();
  TEST_ASSERT_TRUE(MakeSampleConfig().SaveNvs(Keys::kPartitionShared));
  const auto breakPage = [] {
    auto phy = Nvs::Handle::OpenForWrite(Keys::kPartitionShared, Keys::Ns::kRf);
    TEST_ASSERT_TRUE(phy.has_value());
    Flash::FailAt(1);
    TEST_ASSERT_FALSE(phy->SetU8("other", 1));
    Flash::PowerOn();
    TEST_ASSERT_FALSE(Nvs::IsReadable(Keys::kPartitionShared));
  };
  breakPage();
  TEST_ASSERT_FALSE(Config::HasUsableStore());
  breakPage();
  TEST_ASSERT_TRUE(Config::FactoryReset());
  TEST_ASSERT_TRUE(Config::HasUsableStore());
  TEST_ASSERT_FALSE(RawFlashContains(Keys::kPartitionShared, "hunter22"));
}

// ---------------------------------------------------------------------------
// Factory reset
// ---------------------------------------------------------------------------

TEST_CASE("A factory reset cut short leaves nothing that comes back later", "[config][power][reset]")
{
  // With the config on one page, and spread over two
  for (const int networks : {0, 16}) {
    Full before = MakeSampleConfig();
    for (int i = 0; i < networks; ++i) {
      before.wifi.credentialsList.emplace_back(static_cast<uint8_t>(20 + i), "net-" + std::to_string(i), std::string(63, 'x'), WIFI_AUTH_WPA2_PSK);
    }
    const Flash::State start = StateOf(before);
    InitDefault();
    const Full defaults = Snapshot();

    CutEverywhere(start, [&](const char* context) {
      const bool done = Config::FactoryReset();
      TEST_ASSERT_EQUAL_MESSAGE(!Flash::PowerIsOff(), done, context);
      Boot();
      const Full after = Snapshot();
      if (done) {
        AssertConfigEqual(defaults, after);
      }
      TEST_ASSERT_TRUE_MESSAGE(after.backend.authToken.empty() || after.backend == before.backend, context);

      // What reads as gone is gone: storing the sections again, in the order that gives each namespace the index it had,
      // brings nothing back
      const std::size_t left = after.wifi.credentialsList.size();
      TEST_ASSERT_TRUE_MESSAGE(Config::SetRFConfigKeepAliveEnabled(!after.rf.keepAliveEnabled), context);
      TEST_ASSERT_TRUE_MESSAGE(Config::SetWiFiHostname("new-hub"), context);
      TEST_ASSERT_NOT_EQUAL_MESSAGE(0, Config::AddWiFiCredentials("New", "new-password", WIFI_AUTH_WPA2_PSK), context);
      TEST_ASSERT_TRUE_MESSAGE(Config::SetBackendDomain("other.example.org"), context);
      TEST_ASSERT_TRUE_MESSAGE(Config::SetSerialInputConfigEchoEnabled(!after.serialInput.echoEnabled), context);
      Boot();
      TEST_ASSERT_EQUAL_size_t_MESSAGE(left + 1, Config::GetWiFiCredentials().size(), context);
      TEST_ASSERT_FALSE_MESSAGE(Config::HasBackendAuthToken(), context);
      TEST_ASSERT_EQUAL_STRING_MESSAGE(after.wifi.accessPointPassword.c_str(), Config::GetWiFiAccessPointPassword().c_str(), context);

      // and the reset can be done again
      TEST_ASSERT_TRUE_MESSAGE(Config::FactoryReset(), context);
      Boot();
      AssertConfigEqual(defaults, Snapshot());
      TEST_ASSERT_FALSE_MESSAGE(RawFlashContains(Keys::kPartitionCfg, "hunter22"), context);
    });
  }
}
