// The way of a config from the 1.x littlefs file into cfg, with every step of it failing: whatever goes wrong, the only
// copy of the config must never be the one that is erased.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "config_test_helpers.h"
#include "faults.h"
#include "legacy_fixtures.h"

#include "config/Migration.h"
#include "config/Section.h"
#include "Hashing.h"
#include "partition_layout/LiveTable.h"
#include "partition_layout/PartitionTable.h"
#include "SimpleMutex.h"

#include <esp_partition.h>
#include <nvs_flash.h>

#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

using namespace OpenShock;
using namespace ConfigTest;
namespace Keys = ConfigTest::Keys;
namespace Nvs  = OpenShock::Config::Nvs;
namespace PT   = OpenShock::PartitionTable;

// ---------------------------------------------------------------------------
// The live partition table, faked (LiveTable.cpp is device code)
// ---------------------------------------------------------------------------

namespace {
  PT::Bytes s_table;
  PT::ReplaceResult s_replaceResult = PT::ReplaceResult::Written;
  int s_replaceCalls                = 0;
  bool s_allowWrite                 = true;  // what the BeforeTableWrite callback answers
  int s_writesAsked                 = 0;
  std::function<void()> s_duringWrite;       // runs while the table is written
  std::function<void()> s_beforeRestart;     // runs in the BeforeRestart callback
  int s_restartsAsked = 0;

  void put32(uint8_t* p, uint32_t value)
  {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(value >> (8 * i));
  }

  // Just the entry the config migration is about
  PT::Bytes LegacyTable()
  {
    PT::Bytes bytes;
    bytes.fill(0xFF);
    memset(bytes.data(), 0, PT::kEntrySize);
    bytes[0] = PT::kMagic & 0xFF;
    bytes[1] = PT::kMagic >> 8;
    bytes[2] = PT::kTypeData;
    bytes[3] = PT::kSubtypeDataSpiffs;
    put32(&bytes[4], 0x350000);
    put32(&bytes[8], 0x3000);
    memcpy(&bytes[12], "config", 6);
    bytes[32] = PT::kMd5Magic & 0xFF;
    bytes[33] = PT::kMd5Magic >> 8;
    MD5::Digest digest {};
    TEST_ASSERT_TRUE(MD5::compute(bytes.data(), PT::kEntrySize, digest));
    memcpy(&bytes[48], digest.data(), digest.size());
    return bytes;
  }
}  // namespace

bool PT::ReadLiveBytes(Bytes& out)
{
  out = s_table;
  return true;
}

PT::ReplaceResult PT::Replace(const Bytes& next, const Bytes& live)
{
  TEST_ASSERT_TRUE(live == s_table);
  ++s_replaceCalls;
  if (s_duringWrite) s_duringWrite();
  if (s_replaceResult == ReplaceResult::Written) s_table = next;
  return s_replaceResult;
}

namespace {
  const std::vector<uint8_t> kFile(Legacy::kDevelopConfig, Legacy::kDevelopConfig + sizeof(Legacy::kDevelopConfig));

  bool HasSchema(const char* partition)
  {
    auto root      = Nvs::Handle::OpenForLoad(partition, Keys::Ns::kRoot);
    uint8_t schema = 0;
    return root && root->GetU8(Keys::Root::kSchema, schema) == Nvs::Result::Found && schema == Keys::kSchemaVersion;
  }

  Full FileConfig(const std::vector<uint8_t>& file)
  {
    Full config;
    TEST_ASSERT_TRUE(Deserialize(file.data(), file.size(), config));
    config.otaUpdate.Normalize();
    return config;
  }

  // A 1.x hub on its first boot of this firmware: the 1.x table, nothing in NVS, `file` in littlefs. Not booted yet.
  void LegacyHub(const std::vector<uint8_t>& file)
  {
    WipeStore();
    Faults::hiddenPartition = "cfg";
    // The stub's files stand for a littlefs, so the partition must not look erased
    const auto* config = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "config");
    TEST_ASSERT_NOT_NULL(config);
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_erase_range(config, 0, config->size));
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_write(config, 8, "littlefs", 8));
    HostLfs::files()[kLegacyPath]   = file;
    s_table                         = LegacyTable();
    s_replaceResult                 = PT::ReplaceResult::Written;
    s_replaceCalls                  = 0;
    s_allowWrite                    = true;
    s_writesAsked                   = 0;
    s_duringWrite                   = nullptr;
    s_beforeRestart                 = nullptr;
    s_restartsAsked                 = 0;
  }

  // The migration step as its task calls it. True when it rewrote the table and restarted.
  bool Migrate(Config::MigrationResult expected = Config::MigrationResult::Refused)
  {
    auto beforeTableWrite = [] {
      ++s_writesAsked;
      TEST_ASSERT_TRUE(HasSchema("nvs"));  // still open: the task counts its tries there
      return s_allowWrite;
    };
    const int asked    = s_restartsAsked;
    auto beforeRestart = [] {
      ++s_restartsAsked;
      if (s_beforeRestart) s_beforeRestart();
    };
    try {
      TEST_ASSERT_EQUAL(static_cast<int>(expected), static_cast<int>(Config::MigrateToCfgPartition(beforeTableWrite, beforeRestart)));
      TEST_ASSERT_EQUAL_INT(asked, s_restartsAsked);
      return false;
    } catch (const Faults::Restarted&) {
      TEST_ASSERT_EQUAL_INT(asked + 1, s_restartsAsked);  // never restarts without asking
      return true;
    }
  }

  const esp_partition_t* Cfg()
  {
    const auto* cfg = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, Keys::kPartitionCfg);
    TEST_ASSERT_NOT_NULL(cfg);
    return cfg;
  }

  // The table on flash after the retype: `config` is `cfg`, still full of littlefs (the stub's files stand for it), with
  // a secret in its last block
  void Retyped()
  {
    Faults::hiddenPartition = "config";
    nvs_flash_deinit_partition(Keys::kPartitionCfg);
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_erase_range(Cfg(), 0, Cfg()->size));
    const char head[16] = {1, 0, 0, 0, 0x0F, static_cast<char>(0xF0), 0, 8, 'l', 'i', 't', 't', 'l', 'e', 'f', 's'};
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_write(Cfg(), 0x0000, head, sizeof(head)));
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_write(Cfg(), 0x1000, head, sizeof(head)));
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_write(Cfg(), 0x2000, "legacy-secret", 13));
  }

  bool FlashHolds(const char* label, const std::string& needle)
  {
    const auto* partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, label);
    std::string flash(partition->size, '\0');
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_read(partition, 0, flash.data(), flash.size()));
    return flash.find(needle) != std::string::npos;
  }

  constexpr const char* kSecret = "tok_0123456789abcdef";  // the token in kFile
}  // namespace

// ---------------------------------------------------------------------------
// The whole way
// ---------------------------------------------------------------------------

TEST_CASE("A 1.x config with an impossible credential loses only that one", "[config][wifi][legacy]")
{
  Full config         = MakeSampleConfig();
  const auto expected = config;
  config.wifi.credentialsList.emplace_back(200, std::string(40, 's'), "password1", WIFI_AUTH_WPA2_PSK);
  config.wifi.credentialsList.emplace_back(201, "net", std::string(70, 'p'), WIFI_AUTH_WPA2_PSK);
  LegacyHub(Serialize(config));
  Reload();
  TEST_ASSERT_EQUAL_STRING("nvs", Config::StorageLabel());
  AssertConfigEqual(expected, Snapshot());
}

TEST_CASE("A 1.x config goes through the shared nvs into cfg", "[config][migration]")
{
  LegacyHub(kFile);
  Reload();
  TEST_ASSERT_EQUAL_STRING("nvs", Config::StorageLabel());
  AssertConfigEqual(FileConfig(kFile), Snapshot());
  TEST_ASSERT_FALSE(Config::IsMigrationComplete());
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("edited"));
  const Full expected = Snapshot();

  TEST_ASSERT_TRUE(Migrate());
  Retyped();
  Reload();
  TEST_ASSERT_EQUAL_STRING("cfg", Config::StorageLabel());
  AssertConfigEqual(expected, Snapshot());
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());

  // No trace of it anywhere else
  TEST_ASSERT_FALSE(FlashHolds("nvs", kSecret));
  TEST_ASSERT_FALSE(FlashHolds("cfg", "legacy-secret"));

  HostLfs::files().clear();
  Reload();
  AssertConfigEqual(expected, Snapshot());
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());
  TEST_ASSERT_EQUAL_INT(0, HostLfs::writeCount);
}

TEST_CASE("A hub with no 1.x file gets the defaults and migrates", "[config][migration]")
{
  LegacyHub({});
  HostLfs::files().clear();
  Reload();
  TEST_ASSERT_EQUAL_STRING("nvs", Config::StorageLabel());
  AssertConfigEqual(Full(), Snapshot());
  TEST_ASSERT_TRUE(Migrate());
  Retyped();
  Reload();
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());
}

// ---------------------------------------------------------------------------
// The import
// ---------------------------------------------------------------------------

TEST_CASE("An import that fails to write is not marked, blocks the migration and is redone", "[config][migration]")
{
  // A key of every kind and of several sections, and the store's own two
  for (const char* key : {"tx_pin", "1", "token", "enabled", "hostname", "legacy", "schema"}) {
    LegacyHub(kFile);
    Faults::nvsSet = {.where = key, .count = std::strcmp(key, "tx_pin") == 0 ? 0 : 1};
    if (std::strcmp(key, "tx_pin") == 0) {
      Faults::nvsOpen = {.where = "nvs", .count = Faults::kAlways, .skip = 4};  // i8 is not wrapped: fail the opens
    }
    Reload();
    TEST_ASSERT_NULL_MESSAGE(Config::StorageLabel(), key);
    AssertConfigEqual(Full(), Snapshot());
    Faults::nvsSet = Faults::nvsOpen = {};
    TEST_ASSERT_FALSE_MESSAGE(HasSchema("nvs"), key);
    TEST_ASSERT_FALSE_MESSAGE(Migrate(), key);
    TEST_ASSERT_EQUAL_INT(0, s_replaceCalls);

    Reload();
    AssertConfigEqual(FileConfig(kFile), Snapshot());
    TEST_ASSERT_TRUE_MESSAGE(Migrate(), key);
  }
}

TEST_CASE("A 1.x partition that does not read is not a hub without a config", "[config][migration]")
{
  for (int stage = 0; stage < 2; ++stage) {
    int& failures = stage == 0 ? HostLfs::mountFailures : HostLfs::readFailures;

    // Once: read again on the same boot
    LegacyHub(kFile);
    failures = 1;
    Reload();
    AssertConfigEqual(FileConfig(kFile), Snapshot());

    // For a whole boot: nothing is stored, and the next one imports
    LegacyHub(kFile);
    failures = -1;
    Reload();
    TEST_ASSERT_NULL(Config::StorageLabel());
    AssertConfigEqual(Full(), Snapshot());
    TEST_ASSERT_FALSE(HasSchema("nvs"));
    TEST_ASSERT_FALSE(Migrate());
    failures = 0;
    Reload();
    AssertConfigEqual(FileConfig(kFile), Snapshot());
  }
}

TEST_CASE("A 1.x file that is not a valid config is left alone and never migrated away", "[config][migration]")
{
  LegacyHub(std::vector<uint8_t>(kFile.begin(), kFile.begin() + kFile.size() / 2));
  Reload();
  TEST_ASSERT_NULL(Config::StorageLabel());
  TEST_ASSERT_FALSE(HasSchema("nvs"));
  TEST_ASSERT_FALSE(Migrate());

  // The user gives it up
  TEST_ASSERT_TRUE(Config::FactoryReset());
  TEST_ASSERT_EQUAL_STRING("nvs", Config::StorageLabel());
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("new-hub"));
  Reload();
  TEST_ASSERT_EQUAL_STRING("new-hub", Config::GetWiFiHostname().c_str());
  TEST_ASSERT_TRUE(Migrate());
}

TEST_CASE("Without a store every save fails and changes nothing", "[config][migration]")
{
  LegacyHub(kFile);
  Faults::nvsInit = {.where = "nvs", .count = Faults::kAlways, .error = ESP_ERR_NVS_NEW_VERSION_FOUND};
  nvs_flash_deinit_partition("nvs");
  Reload();
  TEST_ASSERT_NULL(Config::StorageLabel());
  TEST_ASSERT_FALSE(Config::SetWiFiHostname("lost"));
  TEST_ASSERT_FALSE(Config::SaveFromJSON("{}"));
  TEST_ASSERT_EQUAL_UINT8(0, Config::AddWiFiCredentials("Net", "password", WIFI_AUTH_WPA2_PSK));
  AssertConfigEqual(Full(), Snapshot());
  TEST_ASSERT_FALSE(Config::IsMigrationComplete());
  TEST_ASSERT_FALSE(Config::FactoryReset());
}

TEST_CASE("One bad network in a 1.x file does not cost the rest", "[config][migration]")
{
  Full sample = MakeSampleConfig();
  sample.wifi.credentialsList.emplace_back(8, "Caf\xe9", "latin-1-name", WIFI_AUTH_WPA2_PSK);
  sample.wifi.credentialsList.emplace_back(9, "Net", "p\xe4ss", WIFI_AUTH_WPA2_PSK);
  sample.wifi.credentialsList.emplace_back(10, std::string(33, 's'), "too long", WIFI_AUTH_WPA2_PSK);
  sample.wifi.credentialsList.emplace_back(11, std::string("a\0b", 3), "nul", WIFI_AUTH_WPA2_PSK);
  sample.wifi.credentialsList.emplace_back(12, "Caf\xc3\xa9", "utf-8", WIFI_AUTH_WPA2_PSK);
  sample.wifi.accessPointSSID = "AP\xff";
  const auto file             = Serialize(sample);

  // rawconfig refuses it whole: there is a user to tell
  TEST_ASSERT_FALSE(Config::HubConfigToJSON(file).has_value());

  LegacyHub(file);
  Reload();
  Full expected                 = MakeSampleConfig();
  expected.wifi.accessPointSSID = Config::WiFiConfig().accessPointSSID;
  expected.wifi.credentialsList.emplace_back(12, "Caf\xc3\xa9", "utf-8", WIFI_AUTH_WPA2_PSK);
  AssertConfigEqual(expected, Snapshot());
  TEST_ASSERT_TRUE(Migrate());
}

TEST_CASE("Settings edited on 1.x after a rollback are imported by the next update", "[config][migration]")
{
  LegacyHub(kFile);
  Reload();
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("only-on-the-pivot"));

  // Unchanged file: the store wins
  Reload();
  TEST_ASSERT_EQUAL_STRING("only-on-the-pivot", Config::GetWiFiHostname().c_str());

  // The hub ran 1.x again, which rewrote the file
  Full edited                   = MakeSampleConfig();
  edited.wifi.hostname          = "edited-on-1x";
  HostLfs::files()[kLegacyPath] = Serialize(edited);

  // An import cut short leaves neither the old nor a mixed config behind
  Faults::nvsSet = {.where = "token", .count = 1};
  Reload();
  TEST_ASSERT_NULL(Config::StorageLabel());
  TEST_ASSERT_FALSE(HasSchema("nvs"));

  Reload();
  AssertConfigEqual(edited, Snapshot());
  TEST_ASSERT_TRUE(Migrate());
  Retyped();
  Reload();
  AssertConfigEqual(edited, Snapshot());
}

// What a 2.x build from before the `legacy` record leaves on the 1.x table
static void DropRecord()
{
  auto root = Nvs::Handle::Open("nvs", Keys::Ns::kRoot, true);
  TEST_ASSERT_TRUE(root && root->Erase(Keys::Root::kLegacy) && root->Commit());
}

TEST_CASE("Settings kept by an early 2.x build are not replaced by the 1.x file", "[config][migration]")
{
  LegacyHub(kFile);
  Reload();
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("changed-on-2x"));
  const Full expected = Snapshot();
  DropRecord();

  // Without the record on flash the file is not given up either
  Faults::nvsSet = {.where = Keys::Root::kLegacy, .count = 1};
  Reload();
  TEST_ASSERT_EQUAL_STRING("nvs", Config::StorageLabel());
  AssertConfigEqual(expected, Snapshot());
  TEST_ASSERT_FALSE(Migrate());

  Reload();
  AssertConfigEqual(expected, Snapshot());

  // From here on an edit made on 1.x is noticed
  Full edited                   = MakeSampleConfig();
  edited.wifi.hostname          = "edited-on-1x";
  HostLfs::files()[kLegacyPath] = Serialize(edited);
  Reload();
  AssertConfigEqual(edited, Snapshot());

  // The same when that build retyped the table as well
  DropRecord();
  HostLfs::files()[kLegacyPath] = kFile;
  Retyped();
  Reload();
  AssertConfigEqual(edited, Snapshot());
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());
}

TEST_CASE("The defaults an early 2.x build stored for an unreadable 1.x file are replaced by it", "[config][migration]")
{
  LegacyHub({});
  HostLfs::files().clear();
  Reload();
  DropRecord();
  HostLfs::files()[kLegacyPath] = kFile;
  Reload();
  AssertConfigEqual(FileConfig(kFile), Snapshot());
  TEST_ASSERT_TRUE(Migrate());
}

TEST_CASE("A 1.x file that is not a config is kept although the store has no record", "[config][migration]")
{
  LegacyHub(kFile);
  Reload();
  DropRecord();
  HostLfs::files()[kLegacyPath] = {1, 2, 3};
  Reload();
  AssertConfigEqual(FileConfig(kFile), Snapshot());
  TEST_ASSERT_FALSE(Migrate());
}

TEST_CASE("A store that cannot be checked against the 1.x file is used but not migrated", "[config][migration]")
{
  LegacyHub(kFile);
  Reload();
  HostLfs::mountFailures = -1;
  Reload();
  TEST_ASSERT_EQUAL_STRING("nvs", Config::StorageLabel());
  AssertConfigEqual(FileConfig(kFile), Snapshot());
  TEST_ASSERT_FALSE(Migrate());
  HostLfs::mountFailures = 0;

  // Newer, but not a config: the same
  HostLfs::files()[kLegacyPath] = {1, 2, 3};
  Reload();
  AssertConfigEqual(FileConfig(kFile), Snapshot());
  TEST_ASSERT_FALSE(Migrate());
  TEST_ASSERT_EQUAL_INT(0, s_replaceCalls);
}

// ---------------------------------------------------------------------------
// The table write
// ---------------------------------------------------------------------------

TEST_CASE("The migration asks flash again right before the table write", "[config][migration]")
{
  LegacyHub(kFile);
  Reload();
  Faults::nvsOpen = {.where = "nvs", .count = Faults::kAlways};
  TEST_ASSERT_FALSE(Migrate());
  Faults::nvsOpen = {};
  TEST_ASSERT_TRUE(Nvs::EraseNamespace("nvs", Keys::Ns::kRoot));
  TEST_ASSERT_FALSE(Migrate());
  TEST_ASSERT_EQUAL_INT(0, s_replaceCalls);
  TEST_ASSERT_EQUAL_INT(0, s_writesAsked);  // a refusal does not cost a try
}

TEST_CASE("The table is not written when the caller calls it off", "[config][migration]")
{
  LegacyHub(kFile);
  Reload();
  s_allowWrite = false;
  TEST_ASSERT_FALSE(Migrate());
  TEST_ASSERT_EQUAL_INT(1, s_writesAsked);
  TEST_ASSERT_EQUAL_INT(0, s_replaceCalls);
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("still-saves"));
  s_allowWrite = true;
  TEST_ASSERT_TRUE(Migrate());
}

TEST_CASE("A table that will not change comes back to a running hub", "[config][migration]")
{
  for (auto result : {PT::ReplaceResult::Restored, PT::ReplaceResult::Untouched}) {
    LegacyHub(kFile);
    Reload();
    s_replaceResult = result;

    // It comes back to a running hub that can still save, instead of restarting
    TEST_ASSERT_FALSE(Migrate());
    TEST_ASSERT_EQUAL_INT(1, s_replaceCalls);
    TEST_ASSERT_TRUE(Config::SetWiFiHostname("still-saves"));

    // How often is the caller's to say (TableAttempts.h): there is no second count in here
    for (int i = 2; i < 10; ++i) {
      TEST_ASSERT_FALSE(Migrate());
      TEST_ASSERT_EQUAL_INT(i, s_replaceCalls);
      TEST_ASSERT_EQUAL_INT(i, s_writesAsked);
    }
    Reload();
    TEST_ASSERT_EQUAL_STRING("still-saves", Config::GetWiFiHostname().c_str());
    s_replaceResult = PT::ReplaceResult::Written;
    TEST_ASSERT_TRUE(Migrate());
  }
}

TEST_CASE("An E-Stop latched before the migration is still latched after it", "[config][migration][estop]")
{
  LegacyHub(kFile);
  Reload();
  TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == Config::LatchSave::Saved);
  TEST_ASSERT_TRUE(Migrate());
  Retyped();
  Reload();
  TEST_ASSERT_EQUAL_STRING("cfg", Config::StorageLabel());
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == Config::LatchLoad::Latched);
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());
}

TEST_CASE("An E-Stop pressed during the table write is stored before the restart", "[config][migration][estop]")
{
  LegacyHub(kFile);
  Reload();
  s_duringWrite = [] {
    TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == Config::LatchSave::Busy);  // NVS is closed
  };
  s_beforeRestart = [] {
    TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == Config::LatchSave::Saved);
  };
  TEST_ASSERT_TRUE(Migrate());
  Retyped();
  Reload();
  TEST_ASSERT_EQUAL_STRING("cfg", Config::StorageLabel());
  TEST_ASSERT_TRUE(Config::LoadEStopLatched() == Config::LatchLoad::Latched);
}

TEST_CASE("A migration that can't reopen NVS asks before it restarts too", "[config][migration][estop]")
{
  for (auto result : {PT::ReplaceResult::Written, PT::ReplaceResult::Restored, PT::ReplaceResult::Untouched}) {
    LegacyHub(kFile);
    Reload();
    s_replaceResult = result;
    s_duringWrite   = [] {
      Faults::nvsInit = {.where = "nvs", .count = Faults::kAlways};
    };
    s_beforeRestart = [] {
      TEST_ASSERT_TRUE(Config::SaveEStopLatched(true) == Config::LatchSave::Failed);  // so the caller holds it back
    };
    TEST_ASSERT_TRUE(Migrate());
    Faults::nvsInit = {};
  }
}

// ---------------------------------------------------------------------------
// The first boot after it
// ---------------------------------------------------------------------------

TEST_CASE("The littlefs in cfg is imported when the shared nvs holds no config", "[config][migration]")
{
  // What an earlier build could leave: retyped although nothing had been imported
  LegacyHub(kFile);
  Retyped();
  Reload();
  TEST_ASSERT_EQUAL_STRING("cfg", Config::StorageLabel());
  AssertConfigEqual(FileConfig(kFile), Snapshot());
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());
}

TEST_CASE("The littlefs in cfg stays while the shared nvs cannot vouch for the config", "[config][migration]")
{
  struct Case {
    const char* name;
    void (*fail)();
  };
  const Case cases[] = {
    {       "shared nvs does not open",
     [] {
     nvs_flash_deinit_partition("nvs");
     Faults::nvsInit = {.where = "nvs", .count = Faults::kAlways, .error = ESP_ERR_NVS_NO_FREE_PAGES};
     }                                                                                                      },
    {"shared nvs is of a newer format",
     [] {
     nvs_flash_deinit_partition("nvs");
     Faults::nvsInit = {.where = "nvs", .count = Faults::kAlways, .error = ESP_ERR_NVS_NEW_VERSION_FOUND};
     }                                                                                                      },
    {       "shared nvs does not read", [] { Faults::nvsOpen = {.where = "nvs", .count = Faults::kAlways}; }},
    {       "shared nvs does not save",
     [] {
     TEST_ASSERT_TRUE(Nvs::EraseNamespace("nvs", Keys::Ns::kRoot));
     Faults::nvsSet = {.where = "token", .count = Faults::kAlways};
     }                                                                                                      },
    {              "cfg does not read",    [] { Faults::read = {.where = "cfg", .count = Faults::kAlways}; }},
  };
  for (const auto& c : cases) {
    LegacyHub(kFile);
    Reload();
    Retyped();
    c.fail();
    Reload();
    TEST_ASSERT_NULL_MESSAGE(Config::StorageLabel(), c.name);
    TEST_ASSERT_FALSE_MESSAGE(Config::IsMigrationComplete(), c.name);

    Faults::reset();
    TEST_ASSERT_TRUE_MESSAGE(FlashHolds("cfg", "legacy-secret"), c.name);
    Faults::hiddenPartition = "config";
    Reload();
    TEST_ASSERT_EQUAL_STRING_MESSAGE("cfg", Config::StorageLabel(), c.name);
    AssertConfigEqual(FileConfig(kFile), Snapshot());
  }
}

TEST_CASE("Erasing the littlefs in cfg survives a power cut at every block", "[config][migration]")
{
  for (int cut = 0; cut < 3; ++cut) {
    LegacyHub(kFile);
    Reload();
    Retyped();
    Faults::erase = {.where = "cfg", .count = Faults::kAlways, .skip = cut};
    Reload();
    // Not moved, so still running from (and saving to) the shared nvs
    TEST_ASSERT_EQUAL_STRING("nvs", Config::StorageLabel());
    TEST_ASSERT_FALSE(Config::IsMigrationComplete());
    TEST_ASSERT_TRUE(Config::SetWiFiHostname("saved-meanwhile"));

    Faults::erase = {};
    Reload();
    TEST_ASSERT_TRUE(Config::IsMigrationComplete());
    TEST_ASSERT_EQUAL_STRING("saved-meanwhile", Config::GetWiFiHostname().c_str());
    TEST_ASSERT_FALSE(FlashHolds("cfg", "legacy-secret"));
  }
}

TEST_CASE("A copy into cfg that fails keeps the config in the shared nvs", "[config][migration]")
{
  LegacyHub(kFile);
  Reload();
  Retyped();
  Faults::nvsSet = {.where = "token", .count = 1};
  Reload();
  TEST_ASSERT_EQUAL_STRING("nvs", Config::StorageLabel());
  AssertConfigEqual(FileConfig(kFile), Snapshot());
  TEST_ASSERT_FALSE(Config::IsMigrationComplete());
  TEST_ASSERT_FALSE(HasSchema("cfg"));

  Reload();
  AssertConfigEqual(FileConfig(kFile), Snapshot());
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());
}

TEST_CASE("An unmarked cfg is not filled while the shared nvs is unknown", "[config][migration]")
{
  WipeStore();
  Faults::hiddenPartition = "config";
  TEST_ASSERT_TRUE(MakeSampleConfig().SaveNvs("nvs"));
  Faults::nvsOpen = {.where = "nvs", .count = Faults::kAlways};
  Reload();
  TEST_ASSERT_NULL(Config::StorageLabel());
  Faults::nvsOpen = {};
  TEST_ASSERT_FALSE(HasSchema("cfg"));

  Reload();
  AssertConfigEqual(MakeSampleConfig(), Snapshot());
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());
}

TEST_CASE("The wipe of the shared nvs after the move is redone when cut short", "[config][migration]")
{
  for (int cut = 0; cut < 5; ++cut) {
    WipeStore();
    Faults::hiddenPartition = "config";
    TEST_ASSERT_TRUE(MakeSampleConfig().SaveNvs("nvs"));
    Faults::erase = {.where = "nvs", .count = Faults::kAlways, .skip = cut};
    Reload();
    TEST_ASSERT_TRUE(Config::IsMigrationComplete());
    Faults::erase = {};
    Reload();
    TEST_ASSERT_FALSE(FlashHolds("nvs", kSecret));
    AssertConfigEqual(MakeSampleConfig(), Snapshot());
  }
}

TEST_CASE("Only a cfg that holds everything unlocks 2.0", "[config][migration]")
{
  InitWith(MakeSampleConfig());
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());

  Faults::nvsOpen = {.where = "cfg", .count = Faults::kAlways};
  TEST_ASSERT_FALSE(Config::IsMigrationComplete());
  Faults::nvsOpen = {};
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());

  // A failed save: some keys may have landed
  Faults::nvsSet = {.where = "token", .count = 1};
  TEST_ASSERT_FALSE(Config::SetBackendAuthToken("new"));
  TEST_ASSERT_FALSE(Config::IsMigrationComplete());
  TEST_ASSERT_TRUE(Config::SetBackendAuthToken("new"));
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());

  Faults::nvsGet = {.where = "hostname", .count = 1};
  Reload();
  TEST_ASSERT_FALSE(Config::IsMigrationComplete());
}

// ---------------------------------------------------------------------------
// Reset, and sections that do not load
// ---------------------------------------------------------------------------

TEST_CASE("A factory reset leaves no secret on flash and does not import the 1.x file again", "[config][migration]")
{
  InitWith(FileConfig(kFile));
  TEST_ASSERT_TRUE(FlashHolds("cfg", kSecret));
  TEST_ASSERT_TRUE(Config::FactoryReset());
  TEST_ASSERT_FALSE(FlashHolds("cfg", kSecret));
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());

  LegacyHub(kFile);
  Reload();
  Faults::erase = {.where = "config", .count = 2};
  TEST_ASSERT_FALSE(Config::FactoryReset());
  TEST_ASSERT_FALSE(FlashHolds("nvs", kSecret));
  TEST_ASSERT_FALSE(Migrate());
  for (int boot = 0; boot < 2; ++boot) {  // the first one cannot erase the file either
    TEST_ASSERT_FALSE(HostLfs::files().empty());
    Reload();
    AssertConfigEqual(Full(), Snapshot());
  }
  TEST_ASSERT_TRUE(HostLfs::files().empty());

  // And one that cannot erase says so
  Faults::erase = {.where = "nvs", .count = Faults::kAlways};
  TEST_ASSERT_FALSE(Config::FactoryReset());
}

TEST_CASE("An unreadable saved WiFi credential cannot be replaced by reusing its ID", "[config][migration]")
{
  InitWith(MakeSampleConfig());
  Faults::nvsGet = {.where = "1", .count = Faults::kAlways};
  Reload();
  TEST_ASSERT_FALSE(Config::IsMigrationComplete());
  TEST_ASSERT_EQUAL_UINT8(0, Config::AddWiFiCredentials("New", "password", WIFI_AUTH_WPA2_PSK));
  Faults::nvsGet = {};
  Reload();
  AssertConfigEqual(MakeSampleConfig(), Snapshot());
}

TEST_CASE("Saving a section that did not load does not delete what is stored", "[config][migration]")
{
  InitWith(MakeSampleConfig());
  Faults::nvsGet = {.where = "hostname", .count = Faults::kAlways};
  Reload();
  TEST_ASSERT_EQUAL_UINT8(0, Config::AddWiFiCredentials("New", "password", WIFI_AUTH_WPA2_PSK));
  Faults::nvsGet = {};

  // Once it reads, the change lands on top of what was there
  TEST_ASSERT_NOT_EQUAL(0, Config::AddWiFiCredentials("New", "password", WIFI_AUTH_WPA2_PSK));
  Reload();
  TEST_ASSERT_EQUAL_size_t(MakeSampleConfig().wifi.credentialsList.size() + 1, Snapshot().wifi.credentialsList.size());
  TEST_ASSERT_EQUAL_STRING("my-hub", Config::GetWiFiHostname().c_str());
}

TEST_CASE("A power cut never leaves the old token with a new domain", "[config][migration]")
{
  for (int cut = 0; cut < 2; ++cut) {
    InitWith(MakeSampleConfig());
    Faults::nvsSet = {.where = cut == 0 ? "domain" : "token", .count = 1};
    TEST_ASSERT_FALSE(Config::SetBackendDomain("other.example.org"));
    Reload();
    TEST_ASSERT_EQUAL_STRING("", Config::GetBackendAuthToken().c_str());
  }
}

TEST_CASE("Setting another backend domain drops the token, setting the same one keeps it", "[config][backend]")
{
  InitWith(MakeSampleConfig());
  const Config::BackendConfig before = Config::GetBackendConfig();
  TEST_ASSERT_TRUE(Config::SetBackendDomain(before.domain));
  TEST_ASSERT_TRUE(Config::IsCurrentBackendConfig(before));

  TEST_ASSERT_TRUE(Config::SetBackendDomain("other.example.org"));
  TEST_ASSERT_FALSE(Config::HasBackendAuthToken());
  Reload();
  TEST_ASSERT_TRUE(Config::GetBackendConfig() == Config::BackendConfig("other.example.org", ""));
}

TEST_CASE("A conditional token change needs the expected domain and token", "[config][backend]")
{
  using Result = Config::BackendTokenUpdate;
  InitWith(MakeSampleConfig());
  const Config::BackendConfig current = Config::GetBackendConfig();
  const Config::BackendConfig stale[] = {
    {"other.example.org", current.authToken},
    {     current.domain,     "other-token"},
  };
  for (const Config::BackendConfig& expected : stale) {
    TEST_ASSERT_TRUE(Config::CompareExchangeBackendAuthToken(expected, "replacement") == Result::Superseded);
    TEST_ASSERT_TRUE(Config::CompareExchangeBackendAuthToken(expected, "") == Result::Superseded);
  }
  Faults::nvsSet = {.where = "token", .count = 1};
  TEST_ASSERT_TRUE(Config::CompareExchangeBackendAuthToken(current, "replacement") == Result::SaveFailed);
  TEST_ASSERT_TRUE(Config::IsCurrentBackendConfig(current));

  TEST_ASSERT_TRUE(Config::CompareExchangeBackendAuthToken(current, "replacement") == Result::Saved);
  Reload();
  TEST_ASSERT_TRUE(Config::GetBackendConfig() == Config::BackendConfig(current.domain, "replacement"));
}

// ---------------------------------------------------------------------------
// The wire and JSON forms
// ---------------------------------------------------------------------------

TEST_CASE("rawconfig only hands out what it takes back", "[config][migration]")
{
  InitDefault();
  constexpr std::size_t kLine = Config::MaxRawSizeForLine(4096, 10);
  static_assert((kLine + 2) / 3 * 4 + 10 <= 4096);
  TinyVec<uint8_t> raw;
  bool overLine = false, overAll = false;
  for (int count = 1; count <= 35 && !overAll; ++count) {
    std::string ssid = std::to_string(count);
    ssid.resize(32, 's');
    TEST_ASSERT_NOT_EQUAL(0, Config::AddWiFiCredentials(ssid, std::string(63, 'p'), WIFI_AUTH_WPA2_PSK));
    if (!Config::GetRaw(raw)) {
      TEST_ASSERT_EQUAL_size_t(0, raw.size());
      overAll = true;
      break;
    }
    const std::size_t size = raw.size();
    TEST_ASSERT_LESS_OR_EQUAL_size_t(Config::kMaxHubConfigSize, size);
    TEST_ASSERT_TRUE(Config::HubConfigToJSON(std::span<const uint8_t>(raw.data(), size)).has_value());
    TEST_ASSERT_TRUE(Config::GetRaw(raw, size));
    TEST_ASSERT_FALSE(Config::GetRaw(raw, size - 1));
    TEST_ASSERT_EQUAL_size_t(0, raw.size());
    TEST_ASSERT_EQUAL(size <= kLine, Config::GetRaw(raw, kLine));
    overLine = overLine || size > kLine;
  }
  TEST_ASSERT_TRUE(overLine);
  TEST_ASSERT_TRUE(overAll);
}

TEST_CASE("A HubConfig that refers to the same strings over and over is refused", "[config][migration]")
{
  namespace Fbs = Serialization::Configuration;
  for (int count : {200, 500}) {
    flatbuffers::FlatBufferBuilder builder;
    auto creds = Fbs::CreateWiFiCredentialsDirect(builder, 1, std::string(32, 's').c_str(), std::string(64, 'p').c_str());
    auto list  = builder.CreateVector(std::vector<flatbuffers::Offset<Fbs::WiFiCredentials>>(count, creds));
    auto wifi  = Fbs::CreateWiFiConfig(builder, 0, 0, list);
    Fbs::FinishHubConfigBuffer(builder, Fbs::CreateHubConfig(builder, 0, wifi));
    const std::span<const uint8_t> buffer(builder.GetBufferPointer(), builder.GetSize());
    TEST_ASSERT_LESS_THAN_size_t(Config::kMaxHubConfigSize, buffer.size());
    TEST_ASSERT_FALSE(Config::HubConfigToJSON(buffer).has_value());
    TEST_ASSERT_FALSE(Config::HubConfigToJSON(buffer, Config::BadStrings::Drop).has_value());
  }
}

TEST_CASE("jsonconfig refuses what it would otherwise lose, before saving anything", "[config][migration][json]")
{
  InitWith(MakeSampleConfig());
  const std::size_t before = UsedEntries();
  for (const char* doc :
       {
         R"({"backend":{"authToken":12345}})",
         R"({"backend":{"domain":false}})",
         R"({"wifi":{"credentials":[{"id":1,"ssid":"ok"},{"id":2,"ssid":""}]}})",
         R"({"wifi":{"credentials":[{"id":1,"ssid":"ok","password":7}]}})",
         R"({"rf":{"txPin":13},"otaUpdate":{"cdnDomain":"a\u0000b"}})",
       })
  {
    TEST_ASSERT_FALSE_MESSAGE(Config::SaveFromJSON(doc), doc);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(before, UsedEntries(), doc);
    AssertConfigEqual(MakeSampleConfig(), Snapshot());
  }
  // An escaped backslash before the same characters is not a NUL
  TEST_ASSERT_TRUE(Config::SaveFromJSON(R"({"wifi":{"credentials":[{"id":1,"ssid":"ok","password":"a\\u0000b"}]}})"));
  TEST_ASSERT_EQUAL_STRING("a\\u0000b", Snapshot().wifi.credentialsList[0].password.c_str());
}

TEST_CASE("A stored string that is not UTF-8 makes the JSON export fail, not the store", "[config][migration][json]")
{
  InitWith(MakeSampleConfig());
  TEST_ASSERT_NOT_EQUAL(0, Config::AddWiFiCredentials("Caf\xe9", "password", WIFI_AUTH_WPA2_PSK));
  TEST_ASSERT_TRUE(Config::GetAsJSON(true).empty());
  TEST_ASSERT_FALSE(Config::SectionBase::First()->Next()->VerifyStored("cfg"));
  TEST_ASSERT_TRUE(Config::IsMigrationComplete());
}
