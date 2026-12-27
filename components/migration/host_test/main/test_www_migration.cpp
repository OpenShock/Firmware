// The www migration against emulated flash: what a hub is left with after a download, write, table write or power
// supply that fails at any point.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "config/Nvs.h"
#include "config/Section.h"
#include "Hashing.h"
#include "http/HTTPRequestManager.h"
#include "hwutil/PartitionUtils.h"
#include "partition_layout/LiveTable.h"
#include "TableAttempts.h"
#include "www/Migration.h"
#include "www/Staging.h"
#include "www/WwwPartition.h"

#include <esp_ota_ops.h>
#include <esp_private/partition_linux.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <nvs_flash.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace OpenShock;
namespace PT       = OpenShock::PartitionTable;
namespace Attempts = OpenShock::Migration::TableAttempts;

namespace {
  constexpr const char* kVersion = "2.0.0-bridge";

  using Image = std::vector<uint8_t>;

  struct Restarted { };

  // ---- The fakes ----

  PT::Bytes s_table;  // the partition table on flash
  PT::ReplaceResult s_replaceResult;
  int s_replaceCalls;

  struct Server {
    Image body;
    std::size_t chunk          = 4096;
    bool sendLength            = true;
    std::size_t cutAt          = SIZE_MAX;  // the connection drops here
    std::size_t corruptFlashAt = SIZE_MAX;  // this byte of the slot goes bad once written
    int requests               = 0;
  } s_server;

  const esp_partition_t* Find(const char* label)
  {
    const esp_partition_t* partition = esp_partition_find_first(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, label);
    TEST_ASSERT_NOT_NULL_MESSAGE(partition, label);
    return partition;
  }

  void BuildTable()
  {
    s_table.fill(0xFF);
    std::size_t pos = 0;
    auto put32      = [](uint8_t* p, uint32_t value) {
      for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(value >> (8 * i));
    };
    // No `www` row: that is what the migration turns static0 into
    for (const char* label : {"nvs", "otadata", "app0", "app1", "cfg", "static0"}) {
      const esp_partition_t* partition = Find(label);
      uint8_t* p                       = s_table.data() + pos;
      p[0]                             = PT::kMagic & 0xFF;
      p[1]                             = PT::kMagic >> 8;
      p[2]                             = static_cast<uint8_t>(partition->type);
      p[3]                             = static_cast<uint8_t>(partition->subtype);
      put32(p + 4, partition->address);
      put32(p + 8, partition->size);
      memset(p + 12, 0, PT::kLabelSize);
      memcpy(p + 12, label, strlen(label));
      put32(p + 28, 0);
      pos += PT::kEntrySize;
    }
    s_table[pos]     = PT::kMd5Magic & 0xFF;
    s_table[pos + 1] = PT::kMd5Magic >> 8;
    MD5::Digest digest {};
    TEST_ASSERT_TRUE(MD5::compute(s_table.data(), pos, digest));
    memcpy(s_table.data() + pos + 16, digest.data(), digest.size());
  }

  bool TableHasWww()
  {
    PT::Table table {};
    TEST_ASSERT_TRUE(PT::Parse(s_table, table).has_value());
    return table.Find("www") != nullptr;
  }

  // ---- The hub ----

  Image ReadFixture(const char* name)
  {
    std::ifstream file(std::string(WWW_FIXTURE_DIR "/") + name, std::ios::binary);
    TEST_ASSERT_TRUE_MESSAGE(file.good(), name);
    return Image(std::istreambuf_iterator<char>(file), {});
  }
  const Image& Portal()
  {
    static const Image image = ReadFixture("portal.www");
    return image;
  }
  const Image& Other()
  {
    static const Image image = ReadFixture("other.www");
    return image;
  }

  Image Read(const char* label, std::size_t length)
  {
    Image bytes(length);
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_read(Find(label), 0, bytes.data(), length));
    return bytes;
  }
  bool Holds(const char* label, const Image& image)
  {
    return Read(label, image.size()) == image;
  }
  void Fill(const char* label, const Image& bytes)
  {
    const esp_partition_t* partition = Find(label);
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_erase_range(partition, 0, partition->size));
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_write(partition, 0, bytes.data(), bytes.size()));
  }

  // The 1.x portal in static0, and the app the update came from in the inactive slot
  const Image& Littlefs()
  {
    static const Image bytes = [] {
      Image b(0x12000, 0x5A);
      const uint8_t start[] = {0x01, 0x00, 0x00, 0x00, 0xF0, 0x0F, 0xFF, 0xF7, 'l', 'i', 't', 't', 'l', 'e', 'f', 's'};
      std::copy(std::begin(start), std::end(start), b.begin());
      return b;
    }();
    return bytes;
  }
  const Image& OldApp()
  {
    static const Image bytes(0x12000, 0xE9);
    return bytes;
  }

  void OpenNvs()
  {
    TEST_ASSERT_TRUE(Config::Nvs::InitPartition("nvs", false));
    TEST_ASSERT_TRUE(Config::Nvs::InitPartition("cfg", false));
  }

  void FreshHub()
  {
    esp_partition_fail_after(SIZE_MAX, 0);
    nvs_flash_deinit_partition("nvs");
    nvs_flash_deinit_partition("cfg");
    TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_erase_partition("nvs"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_erase_partition("cfg"));
    OpenNvs();
    Fill("static0", Littlefs());
    Fill("www", Littlefs());
    Fill("app1", OldApp());
    BuildTable();
    s_replaceResult = PT::ReplaceResult::Written;
    s_replaceCalls  = 0;
    s_server        = {};
    s_server.body   = Portal();
  }

  void Reboot()
  {
    esp_partition_fail_after(SIZE_MAX, 0);  // Power is back
    nvs_flash_deinit_partition("nvs");
    nvs_flash_deinit_partition("cfg");
    OpenNvs();
  }

  // The emulation's running table is fixed: static0's contents move over to the partition that is `www` in it
  void RebootOntoWww()
  {
    Reboot();
    TEST_ASSERT_TRUE(TableHasWww());
    Fill("www", Read("static0", Find("static0")->size));
  }

  const auto kAllow = [] {
    return true;
  };

  int s_restartsAsked;
  // What the E-Stop latch needs to be stored before the restart
  const auto kBeforeRestart = [] {
    ++s_restartsAsked;
    TEST_ASSERT_TRUE(Config::Internal::WriteLock().lock(0));
    Config::Internal::WriteLock().unlock();
    TEST_ASSERT_TRUE(Config::Nvs::Handle::Open("cfg", "estop", true).has_value());
    TEST_ASSERT_TRUE(Config::Nvs::Handle::Open("nvs", "estop", true).has_value());
  };

  // True when the hub restarted
  bool Migrate(const Image& wanted, Www::MigrationResult& result, Www::BeforeTableWrite before = kAllow)
  {
    std::array<uint8_t, 32> digest;
    TEST_ASSERT_TRUE(SHA256::compute(wanted.data(), wanted.size(), digest));
    uint8_t sha256[32];
    std::copy(digest.begin(), digest.end(), sha256);
    HTTP::Client client;
    s_restartsAsked = 0;
    try {
      result = Www::MigrateToWwwPartition(client, "https://example.com/www.bin", sha256, kVersion, before, kBeforeRestart);
      TEST_ASSERT_EQUAL_INT(0, s_restartsAsked);
      return false;
    }
    catch (const Restarted&) {
      TEST_ASSERT_EQUAL_INT(1, s_restartsAsked);
      return true;
    }
  }
  bool Resume(Www::MigrationResult& result, Www::BeforeTableWrite before = kAllow)
  {
    s_restartsAsked = 0;
    try {
      result = Www::ResumeMigration(before, kBeforeRestart);
      TEST_ASSERT_EQUAL_INT(0, s_restartsAsked);
      return false;
    }
    catch (const Restarted&) {
      TEST_ASSERT_EQUAL_INT(1, s_restartsAsked);
      return true;
    }
  }
}  // namespace

void TestRestart()
{
  throw Restarted {};
}

extern "C" int64_t esp_timer_get_time(void)
{
  return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*)
{
  return Find("app1");
}

SimpleMutex& Config::Internal::WriteLock()
{
  static SimpleMutex lock {};
  return lock;
}

bool PT::ReadLiveBytes(Bytes& out)
{
  out = s_table;
  return true;
}

PT::ReplaceResult PT::Replace(const Bytes& next, const Bytes& live)
{
  TEST_ASSERT_TRUE(live == s_table);
  ++s_replaceCalls;
  // Everything that writes flash is quiet by now
  TEST_ASSERT_FALSE(Config::Internal::WriteLock().lock(0));
  TEST_ASSERT_FALSE(Config::Nvs::Handle::Open("nvs", "www", true).has_value());
  if (s_replaceResult == ReplaceResult::Written) {
    s_table = next;
  }
  return s_replaceResult;
}

HTTP::Client::Client() noexcept
  : m_handle(nullptr)
  , m_connectionClose(false)
{
}
HTTP::Client::~Client()
{
}

HTTP::Response<std::size_t> HTTP::Client::Download(std::string_view, const std::map<std::string, std::string>&, GotContentLengthCallback onLength, DownloadCallback onData, std::span<const uint16_t>, uint32_t, uint32_t)
{
  ++s_server.requests;
  if (s_server.sendLength && !onLength(static_cast<int>(s_server.body.size()))) {
    return {RequestResult::Cancelled, 200, 0};
  }
  const std::size_t end = std::min(s_server.cutAt, s_server.body.size());
  std::size_t offset    = 0;
  while (offset < end) {
    const std::size_t length = std::min(s_server.chunk, end - offset);
    if (!onData(offset, s_server.body.data() + offset, length)) {
      return {RequestResult::Cancelled, 200, offset};
    }
    offset += length;
  }
  if (end < s_server.body.size()) {
    return {RequestResult::RequestFailed, 200, offset};
  }
  if (s_server.corruptFlashAt != SIZE_MAX) {
    const uint8_t zero[4] = {};
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_write(Find("app1"), s_server.corruptFlashAt, zero, sizeof(zero)));
  }
  return {RequestResult::Success, 200, offset};
}

TEST_CASE("The www migration, start to finish", "[migration]")
{
  FreshHub();
  Www::MigrationResult result;
  TEST_ASSERT_TRUE(Migrate(Portal(), result));
  TEST_ASSERT_TRUE(TableHasWww());
  TEST_ASSERT_TRUE(Holds("static0", Littlefs()));  // untouched until the hub runs on the new table

  RebootOntoWww();
  TEST_ASSERT_TRUE(Www::RestoreFromStaging() == Www::RestoreResult::Restored);
  TEST_ASSERT_TRUE(Holds("www", Portal()));
  TEST_ASSERT_TRUE(Www::VerifyPartition(Www::FindPartition()));
  TEST_ASSERT_TRUE(Www::InstalledFor() == kVersion);
  TEST_ASSERT_EQUAL_INT(1, s_server.requests);
  TEST_ASSERT_TRUE(Www::RestoreFromStaging() == Www::RestoreResult::NotNeeded);
  TEST_ASSERT_TRUE(Resume(result) == false && result == Www::MigrationResult::NotNeeded);
}

TEST_CASE("A power cut anywhere in the migration is recovered from", "[migration]")
{
  // In units of an erased sector or 4 written bytes: every one of the first few, then a sample up to past the last. The
  // image is written twice, into the slot and over the partition.
  const std::size_t total = 2 * (Portal().size() / 4 + 32) + 500;
  int beforeTable = 0, whileCopying = 0, uncut = 0;
  for (std::size_t after = 1; after < total; after += after < 64 ? 1 : 401) {
    FreshHub();
    esp_partition_fail_after(after, ESP_PARTITION_FAIL_AFTER_MODE_BOTH);
    Www::MigrationResult result;
    bool finished = false;
    if (Migrate(Portal(), result)) {
      // The image is staged; the rest of the budget is spent on copying it. Reboot() would restore the power.
      TEST_ASSERT_TRUE(TableHasWww());
      OpenNvs();
      finished = Www::RestoreFromStaging() == Www::RestoreResult::Restored;
      ++(finished ? uncut : whileCopying);
      Reboot();
      s_server.body.clear();  // From here on without the network
    } else {
      TEST_ASSERT_TRUE(result == Www::MigrationResult::Failed);
      TEST_ASSERT_FALSE(TableHasWww());
      ++beforeTable;
      Reboot();
      if (!Resume(result)) {
        TEST_ASSERT_TRUE(result == Www::MigrationResult::NothingStaged);
        TEST_ASSERT_TRUE(Migrate(Portal(), result));
      }
      Reboot();
    }
    TEST_ASSERT_TRUE(Holds("static0", Littlefs()));  // The 1.x portal was there all along
    const auto restored = Www::RestoreFromStaging();
    TEST_ASSERT_TRUE(restored == (finished ? Www::RestoreResult::NotNeeded : Www::RestoreResult::Restored));
    TEST_ASSERT_TRUE(Holds("www", Portal()));
  }
  // The cuts did land in both halves, and the range covers the whole migration
  TEST_ASSERT_GREATER_THAN_INT(40, beforeTable);
  TEST_ASSERT_GREATER_THAN_INT(20, whileCopying);
  TEST_ASSERT_GREATER_THAN_INT(0, uncut);
}

TEST_CASE("A partition table that never takes is tried a bounded number of times", "[migration]")
{
  FreshHub();
  s_replaceResult = PT::ReplaceResult::Restored;
  auto count      = [] {
    const auto made = Attempts::Made(Attempts::Step::Www, kVersion);
    return made && Attempts::UptimeBeforeNext(*made) && Attempts::Record(Attempts::Step::Www, *made + 1, kVersion);
  };
  int restarts = 0;
  for (int boot = 0; boot < 20; ++boot) {
    Www::MigrationResult result;
    bool restarted = Resume(result, count);
    if (!restarted && result == Www::MigrationResult::NothingStaged) {
      restarted = Migrate(Portal(), result, count);
    }
    restarts += restarted;
    Reboot();
  }
  TEST_ASSERT_EQUAL_INT(Attempts::kMax, s_replaceCalls);
  TEST_ASSERT_EQUAL_INT(Attempts::kMax, restarts);
  TEST_ASSERT_EQUAL_INT(1, s_server.requests);  // The staged image is used again
  TEST_ASSERT_TRUE(Holds("static0", Littlefs()));
}

TEST_CASE("A table write that could not start leaves the hub running", "[migration]")
{
  FreshHub();
  s_replaceResult = PT::ReplaceResult::Untouched;
  Www::MigrationResult result;
  TEST_ASSERT_FALSE(Migrate(Portal(), result));
  TEST_ASSERT_TRUE(result == Www::MigrationResult::Failed);
  // NVS and the config lock are back
  TEST_ASSERT_TRUE(Www::InstalledFor() == kVersion);
  TEST_ASSERT_TRUE(Config::Internal::WriteLock().lock(0));
  Config::Internal::WriteLock().unlock();
}

TEST_CASE("A download that cannot be a www image costs no erase", "[migration]")
{
  Image tooShort(Portal().begin(), Portal().begin() + 63);
  Image tooLong = Portal();
  tooLong[14]   = 0x7F;  // image_len beyond any partition
  for (const Image& body : {Littlefs(), tooShort, tooLong}) {
    for (std::size_t chunk : {std::size_t {1}, std::size_t {63}, std::size_t {4096}}) {
      FreshHub();
      s_server.body  = body;
      s_server.chunk = chunk;
      Www::MigrationResult result;
      TEST_ASSERT_FALSE(Migrate(body, result));
      TEST_ASSERT_TRUE(result == Www::MigrationResult::Failed);
      TEST_ASSERT_TRUE(Holds("app1", OldApp()));
      TEST_ASSERT_EQUAL_INT(0, s_replaceCalls);
    }
  }
}

TEST_CASE("Downloads arrive in any chunking, with or without a length", "[migration]")
{
  for (std::size_t chunk : {std::size_t {7}, std::size_t {64}, std::size_t {65}, std::size_t {70000}}) {
    FreshHub();
    s_server.chunk      = chunk;
    s_server.sendLength = false;
    Www::MigrationResult result;
    TEST_ASSERT_TRUE(Migrate(Portal(), result));
    TEST_ASSERT_TRUE(Holds("app1", Portal()));
  }
}

TEST_CASE("What was not written as downloaded never reaches the partition table", "[migration]")
{
  auto expectFailed = [](const Image& wanted) {
    Www::MigrationResult result;
    TEST_ASSERT_FALSE(Migrate(wanted, result));
    TEST_ASSERT_TRUE(result == Www::MigrationResult::Failed);
    TEST_ASSERT_EQUAL_INT(0, s_replaceCalls);
    TEST_ASSERT_TRUE(Holds("static0", Littlefs()));
  };
  FreshHub();
  s_server.corruptFlashAt = 0x8000;  // the flash went bad under a download that arrived intact
  expectFailed(Portal());
  FreshHub();
  expectFailed(Other());  // not the image that was asked for
  FreshHub();
  s_server.cutAt = 40000;
  expectFailed(Portal());

  // A chunked body with no end
  FreshHub();
  s_server.sendLength = false;
  s_server.body.resize(Find("app1")->size + 4096, 0);
  expectFailed(s_server.body);
}

TEST_CASE("A valid image staged for another firmware does not stand in for the one asked for", "[migration]")
{
  FreshHub();
  Fill("app1", Other());
  Www::MigrationResult result;
  TEST_ASSERT_TRUE(Migrate(Portal(), result));
  TEST_ASSERT_EQUAL_INT(1, s_server.requests);
  TEST_ASSERT_TRUE(Holds("app1", Portal()));
}

TEST_CASE("An image already in static0 only needs the table", "[migration]")
{
  FreshHub();
  Fill("static0", Portal());
  Www::MigrationResult result;
  TEST_ASSERT_TRUE(Resume(result));
  TEST_ASSERT_TRUE(TableHasWww());
  TEST_ASSERT_EQUAL_INT(0, s_server.requests);
  RebootOntoWww();
  TEST_ASSERT_TRUE(Www::RestoreFromStaging() == Www::RestoreResult::NotNeeded);
}

TEST_CASE("Nothing staged leaves a broken portal partition alone", "[migration]")
{
  FreshHub();
  TEST_ASSERT_TRUE(Www::RestoreFromStaging() == Www::RestoreResult::NothingStaged);
  TEST_ASSERT_TRUE(Holds("www", Littlefs()));

  // A staged image that is damaged past its header
  Image damaged = Portal();
  damaged[5000] ^= 1;
  Fill("app1", damaged);
  TEST_ASSERT_TRUE(Www::RestoreFromStaging() == Www::RestoreResult::Failed);
  TEST_ASSERT_TRUE(Holds("www", Littlefs()));
}
