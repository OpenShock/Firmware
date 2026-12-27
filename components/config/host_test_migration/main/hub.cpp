#include <freertos/FreeRTOS.h>

#include "hub.h"

#include "unity.h"

#include "config/Migration.h"
#include "config/Section.h"
#include "Hashing.h"
#include "partition_layout/LiveTable.h"
#include "partition_layout/PartitionTable.h"
#include "TableAttempts.h"

#include "lfs.h"

#include <nvs.h>
#include <nvs_flash.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

using namespace OpenShock;
namespace PT       = OpenShock::PartitionTable;
namespace Attempts = OpenShock::Migration::TableAttempts;

// ---------------------------------------------------------------------------
// The live partition table: just the row the config step is about, from Flash::retyped
// ---------------------------------------------------------------------------

bool PT::ReadLiveBytes(Bytes& out)
{
  auto put32 = [](uint8_t* p, uint32_t value) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(value >> (8 * i));
  };
  const esp_partition_t* config = Flash::Config();
  out.fill(0xFF);
  memset(out.data(), 0, kEntrySize);
  out[0] = kMagic & 0xFF;
  out[1] = kMagic >> 8;
  out[2] = config->type;
  out[3] = config->subtype;
  put32(&out[4], config->address);
  put32(&out[8], config->size);
  memcpy(&out[12], config->label, strlen(config->label));
  out[32] = kMd5Magic & 0xFF;
  out[33] = kMd5Magic >> 8;
  MD5::Digest digest {};
  TEST_ASSERT_TRUE(MD5::compute(out.data(), kEntrySize, digest));
  memcpy(&out[48], digest.data(), digest.size());
  return true;
}

// The erase-to-write window of the table sector itself bricks the hub (docs/STORAGE.md, Recovery) and is not part of
// this: the rewrite happens or it does not.
PT::ReplaceResult PT::Replace(const Bytes& next, const Bytes& live)
{
  Table table {};
  TEST_ASSERT_TRUE(Parse(live, table).has_value());
  TEST_ASSERT_TRUE(Parse(next, table).has_value());
  TEST_ASSERT_NOT_NULL(table.Find("cfg"));
  if (Flash::PowerIsOff()) {
    return ReplaceResult::Untouched;
  }
  Flash::retyped = true;
  return ReplaceResult::Written;
}

// ---------------------------------------------------------------------------
// 1.x firmware
// ---------------------------------------------------------------------------

namespace {
  constexpr const char* kVersion = "2.0.0-bridge";

  // littlefs as the Arduino core's esp_littlefs mounted it, through the counted flash calls
  class Arduino {
  public:
    explicit Arduino(bool format)
    {
      m_config.read = [](const lfs_config*, lfs_block_t block, lfs_off_t off, void* out, lfs_size_t size) {
        return esp_partition_read(Flash::Config(), block * 4096 + off, out, size) == ESP_OK ? 0 : LFS_ERR_IO;
      };
      m_config.prog = [](const lfs_config*, lfs_block_t block, lfs_off_t off, const void* data, lfs_size_t size) {
        return esp_partition_write(Flash::Config(), block * 4096 + off, data, size) == ESP_OK ? 0 : LFS_ERR_IO;
      };
      m_config.erase = [](const lfs_config*, lfs_block_t block) {
        return esp_partition_erase_range(Flash::Config(), block * 4096, 4096) == ESP_OK ? 0 : LFS_ERR_IO;
      };
      m_config.sync = [](const lfs_config*) {
        return 0;
      };
      m_config.read_size      = 128;
      m_config.prog_size      = 128;
      m_config.block_size     = 4096;
      m_config.block_count    = Flash::Config()->size / 4096;
      m_config.block_cycles   = 512;
      m_config.cache_size     = 512;
      m_config.lookahead_size = 128;
      m_mounted               = lfs_mount(&m_lfs, &m_config) == 0;
      if (!m_mounted && format) {
        m_mounted = lfs_format(&m_lfs, &m_config) == 0 && lfs_mount(&m_lfs, &m_config) == 0;
      }
    }
    ~Arduino()
    {
      if (m_mounted) lfs_unmount(&m_lfs);
    }

    bool save(std::span<const uint8_t> data)
    {
      lfs_file_t file;
      if (!m_mounted || lfs_file_open(&m_lfs, &file, "/config", LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC) != 0) return false;
      const bool written = lfs_file_write(&m_lfs, &file, data.data(), data.size()) == static_cast<lfs_ssize_t>(data.size());
      return lfs_file_close(&m_lfs, &file) == 0 && written;
    }

    Hub::File load()
    {
      lfs_file_t file;
      if (!m_mounted || lfs_file_open(&m_lfs, &file, "/config", LFS_O_RDONLY) != 0) return {};
      Hub::File data(lfs_file_size(&m_lfs, &file));
      const lfs_ssize_t got = lfs_file_read(&m_lfs, &file, data.data(), data.size());
      lfs_file_close(&m_lfs, &file);
      return got == static_cast<lfs_ssize_t>(data.size()) ? data : Hub::File {};
    }

  private:
    lfs_t m_lfs {};
    lfs_config m_config {};
    bool m_mounted;
  };
}  // namespace

void Hub::Erase()
{
  PowerDown();
  Flash::PowerOn();
  Flash::retyped = false;
  Flash::Write(Flash::Shared(), Flash::Image(Flash::Shared()->size, 0xFF));
  Flash::Write(Flash::Config(), Flash::Image(Flash::Config()->size, 0xFF));
}

bool Hub::SaveOn1x(std::span<const uint8_t> file)
{
  TEST_ASSERT_FALSE_MESSAGE(Flash::retyped, "1.x does not boot on this table");
  return Arduino(true).save(file);
}

Hub::File Hub::FileOn1x()
{
  return Arduino(false).load();
}

void Hub::FillSharedNvsOn1x()
{
  TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_init_partition("nvs"));
  nvs_handle_t handle;
  TEST_ASSERT_EQUAL(ESP_OK, nvs_open_from_partition("nvs", "phy", NVS_READWRITE, &handle));
  const std::vector<uint8_t> calibration(1904, 0xA5);
  TEST_ASSERT_EQUAL(ESP_OK, nvs_set_blob(handle, "cal_data", calibration.data(), calibration.size()));
  nvs_close(handle);
  TEST_ASSERT_EQUAL(ESP_OK, nvs_open_from_partition("nvs", "nvs.net80211", NVS_READWRITE, &handle));
  char psk[64] = {};
  strcpy(psk, kDriverSecret);
  TEST_ASSERT_EQUAL(ESP_OK, nvs_set_blob(handle, "sta.pswd", psk, sizeof(psk)));
  const std::vector<uint8_t> scan(700, 0x5A);
  TEST_ASSERT_EQUAL(ESP_OK, nvs_set_blob(handle, "sta.apinfo", scan.data(), scan.size()));
  nvs_close(handle);
  PowerDown();
}

// ---------------------------------------------------------------------------
// This firmware
// ---------------------------------------------------------------------------

void Hub::PowerDown()
{
  nvs_flash_deinit_partition("nvs");
  nvs_flash_deinit_partition("cfg");
}

void Hub::Boot()
{
  PowerDown();
  if (Flash::PowerIsOff()) {
    Flash::PowerOn();
  }
  Config::Init();
}

bool Hub::MigrateTable()
{
  try {
    (void)Config::MigrateToCfgPartition([] {
      const auto made = Attempts::Made(Attempts::Step::Config, kVersion);
      return made && Attempts::Record(Attempts::Step::Config, *made + 1, kVersion);
    }, [] {});
    return false;
  }
  catch (const Flash::Restarted&) {
    return true;
  }
}

void Hub::FinishMigration(const ConfigTest::Full& expected, const char* context)
{
  const std::string wanted   = expected.ToJSON();
  const std::string defaults = ConfigTest::Full().ToJSON();
  for (int boot = 0; boot < 64; ++boot) {
    Boot();
    if (Flash::PowerIsOff()) {
      (void)Flash::TakeFailed();
      continue;  // cut short: nobody saw this boot
    }
    if (Flash::TakeFailed() && Config::StorageLabel() == nullptr) {
      TEST_ASSERT_EQUAL_STRING_MESSAGE(defaults.c_str(), Running().c_str(), context);
      TEST_ASSERT_FALSE_MESSAGE(Config::SetWiFiHostname("lost"), context);
      continue;
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(Config::StorageLabel(), context);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(wanted.c_str(), Running().c_str(), context);
    if (Config::IsMigrationComplete()) {
      // And it stays there
      Boot();
      TEST_ASSERT_EQUAL_STRING_MESSAGE("cfg", Config::StorageLabel(), context);
      TEST_ASSERT_EQUAL_STRING_MESSAGE(wanted.c_str(), Running().c_str(), context);
      TEST_ASSERT_TRUE_MESSAGE(Config::IsMigrationComplete(), context);
      return;
    }
    if (!Flash::retyped) {
      (void)MigrateTable();
    }
  }
  TEST_FAIL_MESSAGE(context);
}

std::string Hub::Running()
{
  return ConfigTest::Snapshot().ToJSON();
}

std::string Hub::Decoded(const File& file)
{
  ConfigTest::Full config;
  TEST_ASSERT_TRUE(ConfigTest::Deserialize(file.data(), file.size(), config));
  config.otaUpdate.Normalize();
  return config.ToJSON();
}
