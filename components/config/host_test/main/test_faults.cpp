// What the store does when flash does not cooperate: a `cfg` that does not open, reads, writes and erases that fail, and
// a config the migration firmware never moved into `cfg`. A save must never claim to have worked when it did not, and
// what could not be read must never be written over.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "config_test_helpers.h"

#include "config/Parse.h"

#include <iterator>
#include <string>
#include <vector>

using namespace OpenShock;
using namespace ConfigTest;
namespace Keys = ConfigTest::Keys;
namespace Nvs  = OpenShock::Config::Nvs;

namespace {
  constexpr const char* kImport = R"({"rf":{"txPin":13},"wifi":{"credentials":[{"id":1,"ssid":"Imported"}]}})";

  void MarkStore(const char* partition)
  {
    auto root = Nvs::Handle::OpenForWrite(partition, Keys::Ns::kRoot);
    TEST_ASSERT_TRUE(root && root->SetU8(Keys::Root::kSchema, 1) && root->Commit());
  }

  // Two backends, each with a token only it may see
  const Config::BackendConfig kOldBackend("old.example.org", "old-token");
  const Config::BackendConfig kNewBackend("new.example.org", "new-token");

  void AssertTokenMatchesDomain(const Config::BackendConfig& backend)
  {
    if (!backend.authToken.empty()) {
      TEST_ASSERT_EQUAL_STRING(backend.authToken == kOldBackend.authToken ? "old.example.org" : "new.example.org", backend.domain.c_str());
    }
  }

  // Both what the hub runs on now and what it would run on after a power cut
  void AssertNoTokenExposed()
  {
    AssertTokenMatchesDomain(Config::GetBackendConfig());
    Config::BackendConfig stored;
    TEST_ASSERT_TRUE(stored.LoadNvs(Keys::kPartitionCfg));
    AssertTokenMatchesDomain(stored);
  }

  void InitWithBackend(const Config::BackendConfig& backend)
  {
    Full config;
    config.backend = backend;
    InitWith(config);
  }

  void AssertEverySaveFails()
  {
    const Full before = Snapshot();
    TEST_ASSERT_FALSE(Config::SetBackendAuthToken("new-token"));
    TEST_ASSERT_EQUAL_UINT8(0, Config::AddWiFiCredentials("NewNet", "password", WIFI_AUTH_WPA2_PSK));
    TEST_ASSERT_FALSE(Config::SetOtaUpdateStep(OtaUpdateStep::RollingBack));
    TEST_ASSERT_FALSE(Config::SaveFromJSON(kImport));
    AssertConfigEqual(before, Snapshot());
  }
}  // namespace

TEST_CASE("Without a usable cfg the hub runs on defaults and every save fails", "[config][faults]")
{
  InitWith(MakeSampleConfig());
  for (esp_err_t err : {ESP_ERR_NVS_NEW_VERSION_FOUND, ESP_ERR_NVS_NO_FREE_PAGES, ESP_ERR_NOT_FOUND, ESP_FAIL}) {
    NvsFaults faults;
    faults.initCfg = err;
    Reload();
    TEST_ASSERT_NULL(Config::StorageLabel());
    TEST_ASSERT_FALSE(Config::HasUsableStore());
    AssertConfigEqual(Full(), Snapshot());
    AssertEverySaveFails();
  }

  // Nothing touched what is stored
  Reload();
  TEST_ASSERT_TRUE(Config::HasUsableStore());
  AssertConfigEqual(MakeSampleConfig(), Snapshot());
}

TEST_CASE("A section that failed to load refuses updates and keeps what is stored", "[config][faults]")
{
  InitWith(MakeSampleConfig());
  const std::size_t before = UsedEntries();
  for (const char* ns : {Keys::Ns::kWifiCfg, Keys::Ns::kWifi}) {
    NvsFaults faults;
    faults.readNs = ns;
    Reload();
    TEST_ASSERT_FALSE(Config::HasUsableStore());
    TEST_ASSERT_FALSE(Config::HasWiFiCredentials());

    TEST_ASSERT_EQUAL_UINT8(0, Config::AddWiFiCredentials("NewNet", "password", WIFI_AUTH_WPA2_PSK));
    TEST_ASSERT_FALSE(Config::SetWiFiHostname("other-hub"));
    TEST_ASSERT_FALSE(Config::ClearWiFiCredentials());
    TEST_ASSERT_EQUAL_size_t(before, UsedEntries());
    TEST_ASSERT_TRUE(Config::SetSerialInputConfigEchoEnabled(false));  // the other sections still save
  }

  Reload();
  AssertConfigEqual(MakeSampleConfig(), Snapshot());
}

TEST_CASE("An update after a failed load applies to the stored value once it reads again", "[config][faults]")
{
  InitWith(MakeSampleConfig());
  {
    NvsFaults faults;
    faults.readNs = Keys::Ns::kWifi;
    Reload();
  }
  TEST_ASSERT_FALSE(Config::HasUsableStore());
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("other-hub"));
  TEST_ASSERT_TRUE(Config::HasUsableStore());

  Full expected          = MakeSampleConfig();
  expected.wifi.hostname = "other-hub";
  AssertConfigEqual(expected, Snapshot());
  Reload();
  AssertConfigEqual(expected, Snapshot());
}

TEST_CASE("A jsonconfig import replaces a section that cannot be read", "[config][faults][json]")
{
  InitWith(MakeSampleConfig());
  {
    NvsFaults faults;
    faults.readNs = Keys::Ns::kWifi;
    Reload();
    TEST_ASSERT_TRUE(Config::SaveFromJSON(kImport));
    TEST_ASSERT_TRUE(Config::HasUsableStore());
  }
  const Full imported = Snapshot();
  TEST_ASSERT_EQUAL_size_t(1, imported.wifi.credentialsList.size());
  Reload();
  AssertConfigEqual(imported, Snapshot());
}

TEST_CASE("A failed save is reported, not published, and made up for by the next one", "[config][faults]")
{
  InitWith(MakeSampleConfig());
  {
    NvsFaults faults;
    faults.writeNs = Keys::Ns::kBackend;
    TEST_ASSERT_FALSE(Config::SetBackendAuthToken("new-token"));
    AssertConfigEqual(MakeSampleConfig(), Snapshot());
  }
  TEST_ASSERT_TRUE(Config::SetBackendAuthToken("new-token"));
  Reload();
  TEST_ASSERT_EQUAL_STRING("new-token", Config::GetBackendAuthToken().c_str());
}

TEST_CASE("Setting another backend domain drops the token, setting the same one keeps it", "[config][faults][backend]")
{
  InitWithBackend(kOldBackend);
  TEST_ASSERT_TRUE(Config::SetBackendDomain(kOldBackend.domain));
  TEST_ASSERT_EQUAL_STRING("old-token", Config::GetBackendAuthToken().c_str());

  TEST_ASSERT_TRUE(Config::SetBackendDomain(kNewBackend.domain));
  TEST_ASSERT_FALSE(Config::HasBackendAuthToken());
  Reload();
  TEST_ASSERT_EQUAL_STRING("new.example.org", Config::GetBackendDomain().c_str());
  TEST_ASSERT_FALSE(Config::HasBackendAuthToken());

  // An import that names only a domain does not carry the token over either
  InitWithBackend(kOldBackend);
  TEST_ASSERT_TRUE(Config::SaveFromJSON(R"({"backend":{"domain":"new.example.org"}})"));
  Reload();
  TEST_ASSERT_FALSE(Config::HasBackendAuthToken());
}

TEST_CASE("A backend change cut short at any write never pairs a token with the other domain", "[config][faults][backend]")
{
  using Change           = bool (*)();
  const Change changes[] = {
    [] { return Config::SetBackendConfig(kNewBackend); },
    [] { return Config::SaveFromJSON(R"({"backend":{"domain":"new.example.org","authToken":"new-token"}})"); },
    [] { return Config::SetBackendDomain(kNewBackend.domain); },
  };
  // What may follow a failed change; the save then has no known previous value to go by
  const Change followUps[] = {
    [] { return Config::SetBackendConfig(kNewBackend); },
    [] { return Config::SetBackendDomain(kNewBackend.domain); },
    [] { return Config::SetBackendAuthToken(kOldBackend.authToken); },  // the running domain is still the old one
    [] { return Config::ClearBackendAuthToken(); },
  };
  constexpr int kMaxWrites = 10;  // more than any of these saves takes

  for (Change change : changes) {
    int failures = 0;
    for (int writes = 0; writes < kMaxWrites; ++writes) {
      for (Change followUp : followUps) {
        for (int retryWrites = 0; retryWrites < kMaxWrites; ++retryWrites) {
          InitWithBackend(kOldBackend);
          NvsFaults faults;
          faults.keyWritesLeft = writes;
          const bool changed   = change();
          AssertNoTokenExposed();
          if (changed) {
            break;  // nothing was cut short
          }
          ++failures;
          TEST_ASSERT_EQUAL_STRING("old.example.org", Config::GetBackendDomain().c_str());

          faults.keyWritesLeft = retryWrites;
          const bool retried   = followUp();
          AssertNoTokenExposed();

          faults.keyWritesLeft = -1;
          if (!retried) {
            TEST_ASSERT_TRUE(followUp());
            AssertNoTokenExposed();
          }
          const Full expected = Snapshot();
          Reload();
          AssertConfigEqual(expected, Snapshot());
        }
      }
    }
    TEST_ASSERT_GREATER_THAN_INT(0, failures);
  }
}

TEST_CASE("A failed token change on the same domain keeps the stored token", "[config][faults][backend]")
{
  InitWithBackend(kOldBackend);
  for (int attempt = 0; attempt < 2; ++attempt) {  // the second one without a known previous value
    NvsFaults faults;
    faults.keyWritesLeft = attempt;                // the retry writes the domain again first
    TEST_ASSERT_FALSE(Config::SetBackendAuthToken("replacement"));
  }
  Reload();
  TEST_ASSERT_EQUAL_STRING("old-token", Config::GetBackendAuthToken().c_str());
}

TEST_CASE("A conditional token change needs the expected domain and token", "[config][faults][backend]")
{
  using Result = Config::BackendTokenUpdate;
  InitWithBackend(kOldBackend);
  const std::size_t before            = UsedEntries();
  const Config::BackendConfig stale[] = {
    kNewBackend,
    {kNewBackend.domain, kOldBackend.authToken},
    {kOldBackend.domain, kNewBackend.authToken},
  };
  for (const Config::BackendConfig& expected : stale) {
    TEST_ASSERT_FALSE(Config::IsCurrentBackendConfig(expected));
    TEST_ASSERT_TRUE(Config::CompareExchangeBackendAuthToken(expected, "replacement") == Result::Superseded);
    TEST_ASSERT_TRUE(Config::CompareExchangeBackendAuthToken(expected, "") == Result::Superseded);
  }
  TEST_ASSERT_EQUAL_size_t(before, UsedEntries());
  TEST_ASSERT_TRUE(Config::IsCurrentBackendConfig(kOldBackend));

  {
    NvsFaults faults;
    faults.writeNs = Keys::Ns::kBackend;
    TEST_ASSERT_TRUE(Config::CompareExchangeBackendAuthToken(kOldBackend, "replacement") == Result::SaveFailed);
    TEST_ASSERT_TRUE(Config::CompareExchangeBackendAuthToken(kNewBackend, "replacement") == Result::Superseded);
  }
  TEST_ASSERT_TRUE(Config::IsCurrentBackendConfig(kOldBackend));

  TEST_ASSERT_TRUE(Config::CompareExchangeBackendAuthToken(kOldBackend, "replacement") == Result::Saved);
  Reload();
  const Config::BackendConfig replaced = Config::GetBackendConfig();
  TEST_ASSERT_TRUE(replaced == Config::BackendConfig(kOldBackend.domain, "replacement"));
  TEST_ASSERT_TRUE(Config::CompareExchangeBackendAuthToken(replaced, "") == Result::Saved);
  Reload();
  TEST_ASSERT_FALSE(Config::HasBackendAuthToken());
}

TEST_CASE("After a failed save, an update that changes nothing still has to reach flash", "[config][faults]")
{
  InitDefault();
  {
    NvsFaults faults;
    faults.writeNs = Keys::Ns::kOta;
    TEST_ASSERT_TRUE(Config::SetOtaUpdateStep(OtaUpdateStep::None));  // flash is as the cache has it: nothing to write
    TEST_ASSERT_FALSE(Config::SetOtaUpdateStep(OtaUpdateStep::Updating));
    TEST_ASSERT_FALSE(Config::SetOtaUpdateStep(OtaUpdateStep::None));
  }
  {
    // As a save that failed after writing the step leaves it
    auto ota = Nvs::Handle::OpenForWrite(Keys::kPartitionCfg, Keys::Ns::kOta);
    TEST_ASSERT_TRUE(ota && ota->SetU8("step", static_cast<uint8_t>(OtaUpdateStep::Updating)) && ota->Commit());
  }
  TEST_ASSERT_TRUE(Config::SetOtaUpdateStep(OtaUpdateStep::None));
  Reload();
  TEST_ASSERT_TRUE(Config::GetOtaUpdateStep() == OtaUpdateStep::None);
}

TEST_CASE("An empty store and one with settings are usable", "[config][faults][usable]")
{
  InitDefault();
  TEST_ASSERT_TRUE(Config::HasUsableStore());
  InitWith(MakeSampleConfig());
  TEST_ASSERT_TRUE(Config::HasUsableStore());
}

TEST_CASE("A config left in the shared nvs makes an unmarked cfg unusable", "[config][faults][usable]")
{
  // The copy never happened: cfg empty, the shared partition filled and marked
  WipeStore();
  TEST_ASSERT_TRUE(MakeSampleConfig().SaveNvs(Keys::kPartitionShared));
  MarkStore(Keys::kPartitionShared);
  Reload();
  TEST_ASSERT_FALSE(Config::HasUsableStore());

  // The copy was cut short: some sections in cfg, but not the marker, which goes last
  TEST_ASSERT_TRUE(Config::SetBackendAuthToken("token"));
  TEST_ASSERT_FALSE(Config::HasUsableStore());

  // Copied and marked, the cleanup of the shared partition still to come
  MarkStore(Keys::kPartitionCfg);
  TEST_ASSERT_TRUE(Config::HasUsableStore());
}

TEST_CASE("Any section left in the shared nvs counts, marked or not", "[config][faults][usable]")
{
  for (const char* ns : Keys::Ns::kAll) {
    InitDefault();
    {
      auto handle = Nvs::Handle::OpenForWrite(Keys::kPartitionShared, ns);
      TEST_ASSERT_TRUE(handle && handle->SetU8("key", 1) && handle->Commit());
    }
    TEST_ASSERT_FALSE_MESSAGE(Config::HasUsableStore(), ns);

    // A namespace whose keys were moved out stays behind, empty
    TEST_ASSERT_TRUE(Nvs::PurgeNamespace(Keys::kPartitionShared, ns));
    TEST_ASSERT_TRUE(NamespaceExists(Keys::kPartitionShared, ns));
    TEST_ASSERT_TRUE_MESSAGE(Config::HasUsableStore(), ns);
  }
}

TEST_CASE("What HasUsableStore cannot read counts as unusable", "[config][faults][usable]")
{
  InitWith(MakeSampleConfig());
  {
    NvsFaults faults;
    faults.readNs = Keys::Ns::kRoot;
    TEST_ASSERT_FALSE(Config::HasUsableStore());
    faults.partition = Keys::kPartitionShared;
    TEST_ASSERT_FALSE(Config::HasUsableStore());
    faults.readNs = Keys::Ns::kEstop;
    TEST_ASSERT_FALSE(Config::HasUsableStore());

    MarkStore(Keys::kPartitionCfg);  // the shared partition no longer matters
    TEST_ASSERT_TRUE(Config::HasUsableStore());
  }
}

TEST_CASE("Factory reset leaves no secret in raw flash, in either partition", "[config][faults][reset]")
{
  InitWith(MakeSampleConfig());
  TEST_ASSERT_TRUE(Config::SetBackendAuthToken("replaced-token"));  // leaves the old one behind as a deleted entry
  TEST_ASSERT_TRUE(MakeSampleConfig().SaveNvs(Keys::kPartitionShared));
  MarkStore(Keys::kPartitionShared);
  {
    auto phy = Nvs::Handle::OpenForWrite(Keys::kPartitionShared, "phy");
    TEST_ASSERT_TRUE(phy && phy->SetU8("cal", 7) && phy->Commit());
  }
  const char* secrets[] = {"hunter22", "ap-s3cret!", "tok_0123456789abcdef"};
  for (const char* secret : secrets) {
    TEST_ASSERT_TRUE_MESSAGE(RawFlashContains(Keys::kPartitionCfg, secret), secret);
    TEST_ASSERT_TRUE_MESSAGE(RawFlashContains(Keys::kPartitionShared, secret), secret);
  }

  TEST_ASSERT_TRUE(Config::FactoryReset());
  for (const char* secret : secrets) {
    TEST_ASSERT_FALSE_MESSAGE(RawFlashContains(Keys::kPartitionCfg, secret), secret);
    TEST_ASSERT_FALSE_MESSAGE(RawFlashContains(Keys::kPartitionShared, secret), secret);
  }
  AssertConfigEqual(Full(), Snapshot());
  TEST_ASSERT_TRUE(Config::HasUsableStore());

  // What ESP-IDF keeps in the shared partition stays
  auto phy    = Nvs::Handle::OpenForLoad(Keys::kPartitionShared, "phy");
  uint8_t cal = 0;
  TEST_ASSERT_TRUE(phy && phy->GetU8("cal", cal) == Nvs::Result::Found);
  TEST_ASSERT_EQUAL_UINT8(7, cal);
}

TEST_CASE("Factory reset brings back a cfg that did not open or load", "[config][faults][reset]")
{
  InitWith(MakeSampleConfig());
  {
    NvsFaults faults;
    faults.initCfg = ESP_ERR_NVS_NEW_VERSION_FOUND;
    Reload();
  }
  TEST_ASSERT_TRUE(Config::FactoryReset());
  TEST_ASSERT_EQUAL_STRING(Keys::kPartitionCfg, Config::StorageLabel());
  TEST_ASSERT_TRUE(Config::HasUsableStore());
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("new-hub"));
  Reload();
  TEST_ASSERT_EQUAL_STRING("new-hub", Config::GetWiFiHostname().c_str());

  {
    NvsFaults faults;
    faults.readNs = Keys::Ns::kRf;
    Reload();
    TEST_ASSERT_TRUE(Config::FactoryReset());
    TEST_ASSERT_TRUE(Config::SetRFConfigKeepAliveEnabled(false));
  }
}

TEST_CASE("A factory reset that cannot erase reports it and leaves the hub as it was", "[config][faults][reset]")
{
  InitWith(MakeSampleConfig());
  {
    NvsFaults faults;
    faults.eraseCfg = ESP_FAIL;
    TEST_ASSERT_FALSE(Config::FactoryReset());
    AssertConfigEqual(MakeSampleConfig(), Snapshot());

    faults.initCfg = ESP_ERR_NOT_FOUND;  // and cfg does not open again either
    TEST_ASSERT_FALSE(Config::FactoryReset());
    TEST_ASSERT_FALSE(Config::HasUsableStore());
    AssertEverySaveFails();
  }
  {
    NvsFaults faults;
    faults.partition = Keys::kPartitionShared;
    faults.readNs    = Keys::Ns::kWifi;
    TEST_ASSERT_FALSE(Config::FactoryReset());  // cfg is erased, the shared copy may not be
    AssertConfigEqual(Full(), Snapshot());
  }
  TEST_ASSERT_TRUE(Config::FactoryReset());
}

TEST_CASE("A NUL in any string of a jsonconfig document rejects all of it", "[config][faults][json]")
{
  InitWith(MakeSampleConfig());
  const std::size_t before = UsedEntries();
  TEST_ASSERT_FALSE(Config::SaveFromJSON(R"({"rf":{"txPin":13},"otaUpdate":{"cdnDomain":"fw\u0000.example.org"}})"));
  TEST_ASSERT_FALSE(Config::SaveFromJSON(R"({"rf":{"txPin":13},"otaUpdate":{"cdnDomain":"fw\\\u0000"}})"));
  TEST_ASSERT_EQUAL_size_t(before, UsedEntries());
  AssertConfigEqual(MakeSampleConfig(), Snapshot());

  // An escaped backslash followed by the text u0000 is not a NUL
  TEST_ASSERT_TRUE(Config::SaveFromJSON(R"({"wifi":{"credentials":[{"id":1,"ssid":"a\\u0000"}]}})"));
  TEST_ASSERT_EQUAL_STRING("a\\u0000", Config::GetWiFiCredentials()[0].ssid.c_str());
}

TEST_CASE("A config that is not valid UTF-8 exports as nothing, not as a cut document", "[config][faults][json]")
{
  Full config                 = MakeSampleConfig();
  config.wifi.credentialsList = {Config::WiFiCredentials(1, "Caf\xE9", "hunter22")};
  InitWith(config);
  TEST_ASSERT_TRUE(Config::GetAsJSON(true).empty());
}

TEST_CASE("Parse::JsonArray reports the entries it drops", "[config][faults][json]")
{
  std::vector<Config::WiFiCredentials> list;
  JSON::JsonDocument doc;
  TEST_ASSERT_TRUE(doc.parse(R"([{"id":1,"ssid":"ok"},{"id":2,"ssid":""}])"));
  TEST_ASSERT_FALSE(Config::Parse::JsonArray(list, doc.root()));
  TEST_ASSERT_EQUAL_size_t(1, list.size());
  TEST_ASSERT_TRUE(doc.parse(R"([{"id":1,"ssid":"ok"}])"));
  TEST_ASSERT_TRUE(Config::Parse::JsonArray(list, doc.root()));
  TEST_ASSERT_EQUAL_size_t(1, list.size());
}
