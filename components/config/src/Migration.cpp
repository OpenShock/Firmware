#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "config/Migration.h"

const char* const TAG = "ConfigMigration";

#include "config/Nvs.h"
#include "config/Section.h"
#include "config/Store.h"
#include "Logging.h"
#include "partition_layout/LiveTable.h"
#include "partition_layout/PartitionTable.h"
#include "SimpleMutex.h"

#include <esp_system.h>
#include <nvs_flash.h>

#include <memory>

using namespace OpenShock;
namespace PT = OpenShock::PartitionTable;

namespace {
  constexpr const char* kSharedPartition = "nvs";

  // How often the table write was tried: outside the config's namespaces, so it is not copied into cfg
  constexpr const char* kMigrationNamespace = "migration";
  constexpr const char* kAttemptsKey        = "cfg_attempts";

  // Whether another table write may be tried now; counts it when it may.
  bool countAttempt()
  {
    auto handle      = Config::Nvs::Handle::Open(kSharedPartition, kMigrationNamespace, true);
    uint8_t attempts = 0;
    if (!handle || !Config::Nvs::Load(*handle, kAttemptsKey, attempts, 0)) {
      OS_LOGE(TAG, "Cannot read how often the partition table was tried; not migrating");
      return false;
    }
    if (attempts >= Config::kMaxCfgAttempts) {
      OS_LOGE(TAG, "The partition table did not change in %u attempts; giving up", attempts);
      return false;
    }
    if (xTaskGetTickCount() / configTICK_RATE_HZ < attempts * Config::kCfgAttemptBackoffSecs) {
      OS_LOGW(TAG, "Attempt %u at the partition table failed; trying again later", attempts);
      return false;
    }
    if (!handle->SetU8(kAttemptsKey, attempts + 1) || !handle->Commit()) {
      OS_LOGE(TAG, "Cannot count the attempt; not migrating");
      return false;
    }
    return true;
  }

  // The WiFi driver's own store from the Arduino builds: one STA profile, with the password in plain text. Nothing
  // reads it any more (CONFIG_ESP_WIFI_NVS_ENABLED=n).
  constexpr const char* kWifiDriverNamespace = "nvs.net80211";

  void dropWifiDriverStore()
  {
    if (Config::Nvs::EraseNamespace(kSharedPartition, kWifiDriverNamespace)) {
      OS_LOGI(TAG, "Dropped the WiFi driver's stale NVS store (%s), if it had one", kWifiDriverNamespace);
    }
  }
}  // namespace

Config::MigrationResult Config::MigrateToCfgPartition()
{
  // A raw table and a parsed one come to some 6.5 KiB: on the heap, not the caller's stack
  struct Tables {
    PT::Bytes live;
    PT::Bytes next;
    PT::Table parsed;
  };
  auto tables = std::make_unique<Tables>();

  if (!PT::ReadLiveBytes(tables->live) || !PT::Parse(tables->live, tables->parsed)) {
    OS_LOGE(TAG, "Cannot read the partition table; not migrating");
    return MigrationResult::Refused;
  }
  if (tables->parsed.Find("cfg") != nullptr) {
    return MigrationResult::NotNeeded;
  }
  const PT::Entry* config = tables->parsed.Find("config");
  if (config == nullptr || config->type != PT::kTypeData || config->subtype != PT::kSubtypeDataSpiffs) {
    OS_LOGE(TAG, "No 1.x littlefs config partition; not migrating");
    return MigrationResult::Refused;
  }

  // Held to the end: from here no config write can start
  ScopedLock configLock(&Internal::WriteLock());

  // The retype hands the partition to NVS, and the next boot erases what littlefs left in it
  if (!Internal::IsLegacyPartitionDisposable()) {
    OS_LOGE(TAG, "The 1.x config is not known to be in the shared nvs partition; retyping config could lose it");
    return MigrationResult::Refused;
  }

  tables->next = tables->live;
  if (auto retyped = PT::Retype(tables->next, "config", PT::kTypeData, PT::kSubtypeDataNvs, "cfg"); !retyped) {
    OS_LOGE(TAG, "Cannot retype the config partition: %s", PT::RetypeErrorName(retyped.error()));
    return MigrationResult::Refused;
  }

  if (!countAttempt()) {
    return MigrationResult::Refused;
  }

  OS_LOGW(TAG, "Retyping the config partition as cfg. Do not unplug the hub.");
  dropWifiDriverStore();
  nvs_flash_deinit();
  vTaskDelay(pdMS_TO_TICKS(100));

  switch (PT::Replace(tables->next, tables->live)) {
    case PT::ReplaceResult::Written:
      // The running firmware keeps the table it loaded at boot: a restart is the one clean way onto the new one
      OS_LOGI(TAG, "Partition table rewritten; restarting into the cfg config store");
      esp_restart();
    case PT::ReplaceResult::Restored:
      OS_LOGE(TAG, "The partition table would not change; it is the old one again");
      break;
    case PT::ReplaceResult::Untouched:
      OS_LOGE(TAG, "The partition table was not touched");
      break;
  }
  // The hub is on the table it booted from, so it only needs NVS back
  if (!Nvs::InitPartition(kSharedPartition, false)) {
    esp_restart();
  }
  return MigrationResult::Refused;
}
