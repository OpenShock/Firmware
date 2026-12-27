#include <freertos/FreeRTOS.h>

#include "config_test_helpers.h"

#include "faults.h"
#include "unity.h"

#include <nvs_flash.h>

using namespace OpenShock;

namespace ConfigTest {
  static void wipePartition(const char* label)
  {
    nvs_flash_deinit_partition(label);  // ESP_ERR_NVS_NOT_INITIALIZED when it is not up, which is fine
    TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_erase_partition(label));
  }

  void WipeStore()
  {
    Faults::reset();
    wipePartition(Keys::kPartitionCfg);
    wipePartition(Keys::kPartitionShared);
    // Back up right away, so a test can write straight into either store; Config::Init's own init is then a no-op
    TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_init_partition(Keys::kPartitionCfg));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_init_partition(Keys::kPartitionShared));
    HostLfs::reset();
  }

  void InitDefault()
  {
    WipeStore();
    Config::Init();
  }

  bool InitFromLegacy(const uint8_t* data, std::size_t size)
  {
    WipeStore();
    Full expected;
    const bool parses = data != nullptr && Deserialize(data, size, expected);
    if (data != nullptr) {
      HostLfs::files()[kLegacyPath].assign(data, data + size);
    }
    Config::Init();
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, HostLfs::writeCount, "the 1.x file must be left untouched");
    if (!parses) {
      return false;
    }
    // Imported when what the hub runs with is what the file held (as this firmware decodes it)
    // Deserialize decodes the wire values before the section normalizes the legacy CDN.
    expected.otaUpdate.Normalize();
    return expected.ToJSON() == Snapshot().ToJSON();
  }

  void Reload()
  {
    Config::Init();
  }

  void InitWith(const Full& config)
  {
    WipeStore();
    TEST_ASSERT_TRUE(config.SaveNvs(Keys::kPartitionCfg));
    Reload();
  }

  std::size_t UsedEntries()
  {
    nvs_stats_t stats {};
    TEST_ASSERT_EQUAL(ESP_OK, nvs_get_stats(Keys::kPartitionCfg, &stats));
    return stats.used_entries;
  }

  bool NamespaceExists(const char* partition, const char* ns)
  {
    return OpenShock::Config::Nvs::Handle::Open(partition, ns, false).has_value();
  }

  std::size_t KeyCount(const char* partition, const char* ns)
  {
    auto handle = OpenShock::Config::Nvs::Handle::Open(partition, ns, false);
    if (!handle) {
      return 0;
    }
    std::size_t count = 0;
    TEST_ASSERT_TRUE(handle->ForEachKey(NVS_TYPE_ANY, [&](const char*) { ++count; }));
    return count;
  }
}  // namespace ConfigTest
