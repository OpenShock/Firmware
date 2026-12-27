#include <freertos/FreeRTOS.h>

#include "www/Migration.h"

const char* const TAG = "WwwMigration";

#include "config/Nvs.h"
#include "config/Section.h"
#include "hwutil/PartitionUtils.h"
#include "Logging.h"
#include "partition_layout/LiveTable.h"
#include "partition_layout/PartitionTable.h"
#include "SimpleMutex.h"
#include "www/Staging.h"
#include "www/WwwImage.h"
#include "www/WwwPartition.h"

#include <esp_partition.h>
#include <esp_system.h>
#include <nvs_flash.h>

#include <array>
#include <memory>
#include <optional>

using namespace OpenShock;
namespace PT = OpenShock::PartitionTable;

namespace {
  constexpr const char* kStaticLabel = "static0";  // the 1.x entry the www partition takes over

  // Every NVS partition the firmware opens
  constexpr const char* kNvsPartitions[] = {"nvs", "cfg"};

  // Two raw tables (3 KiB each) and a parsed one (some 3.4 KiB) come to close to 9.5 KiB: on the heap, not the
  // caller's stack
  struct Tables {
    PT::Bytes live;
    PT::Bytes next;
    PT::Table parsed;
  };

  // Everything that can refuse the migration without touching flash. On success `tables->next` is the table to write
  // and `staticPartition` the partition it retypes.
  std::optional<Www::MigrationResult> prepare(Tables& tables, const esp_partition_t*& staticPartition)
  {
    if (!PT::ReadLiveBytes(tables.live) || !PT::Parse(tables.live, tables.parsed)) {
      OS_LOGE(TAG, "Cannot read the partition table; not migrating");
      return Www::MigrationResult::Refused;
    }
    if (tables.parsed.Find(Www::kPartitionLabel) != nullptr) {
      return Www::MigrationResult::NotNeeded;
    }
    const PT::Entry* entry = tables.parsed.Find(kStaticLabel);
    if (entry == nullptr || entry->type != PT::kTypeData || entry->subtype != PT::kSubtypeDataSpiffs) {
      OS_LOGE(TAG, "No 1.x littlefs static0 partition; not migrating");
      return Www::MigrationResult::Refused;
    }
    staticPartition = FindStaticPartition();
    if (staticPartition == nullptr || staticPartition->address != entry->offset || staticPartition->size != entry->size) {
      OS_LOGE(TAG, "The running partition table does not match the one on flash; not migrating");
      return Www::MigrationResult::Refused;
    }

    tables.next = tables.live;
    if (auto retyped = PT::Retype(tables.next, kStaticLabel, static_cast<uint8_t>(Www::kPartitionType), static_cast<uint8_t>(Www::kPartitionSubtype), Www::kPartitionLabel); !retyped) {
      OS_LOGE(TAG, "Cannot retype the static0 partition: %s", PT::RetypeErrorName(retyped.error()));
      return Www::MigrationResult::Refused;
    }
    return std::nullopt;
  }

  // Restarts unless the table on flash was never touched
  Www::MigrationResult writeTable(const Tables& tables, Www::BeforeTableWrite beforeTableWrite, Www::BeforeRestart beforeRestart)
  {
    if (!beforeTableWrite()) {
      return Www::MigrationResult::Failed;
    }

    // Quiesce as the config step does: no config write can start and NVS is closed
    OS_LOGW(TAG, "Retyping the static0 partition as www. Do not unplug the hub.");
    ScopedLock configLock(&Config::Internal::WriteLock());
    bool wasOpen[std::size(kNvsPartitions)];
    for (std::size_t i = 0; i < std::size(kNvsPartitions); ++i) {
      wasOpen[i] = nvs_flash_deinit_partition(kNvsPartitions[i]) == ESP_OK;
    }

    const PT::ReplaceResult result = PT::Replace(tables.next, tables.live);
    // Whatever came of it, this firmware still runs on the table it loaded at boot, and the NVS partitions are in both
    bool reopened = true;
    for (std::size_t i = 0; i < std::size(kNvsPartitions); ++i) {
      reopened &= !wasOpen[i] || Config::Nvs::InitPartition(kNvsPartitions[i], false);
    }

    switch (result) {
      case PT::ReplaceResult::Written:
        OS_LOGI(TAG, "Partition table rewritten; restarting into the www partition");
        break;
      case PT::ReplaceResult::Restored:
        OS_LOGE(TAG, "The partition table is the old one again; restarting on it");
        break;
      case PT::ReplaceResult::Untouched:
        // Nothing changed, so there is nothing to restart for, as long as NVS comes back
        if (reopened) {
          OS_LOGE(TAG, "The partition table was not touched");
          return Www::MigrationResult::Failed;
        }
        OS_LOGE(TAG, "The partition table was not touched, but NVS does not reopen; restarting");
        break;
    }
    // The running firmware keeps the table it loaded at boot: a restart is the one clean way onto the new one. The
    // loaded partition records are left alone, other tasks still hold pointers to them.
    configLock.unlock();
    beforeRestart();
    esp_restart();
  }
}  // namespace

Www::MigrationResult Www::MigrateToWwwPartition(HTTP::Client& client, std::string_view url, const uint8_t (&sha256)[32], std::string_view version, BeforeTableWrite beforeTableWrite, BeforeRestart beforeRestart)
{
  auto tables                            = std::make_unique<Tables>();
  const esp_partition_t* staticPartition = nullptr;
  if (auto refused = prepare(*tables, staticPartition)) {
    return *refused;
  }
  if (!StageImage(client, url, sha256, staticPartition->size)) {
    return MigrationResult::Failed;
  }
  if (!SetInstalledFor(version)) {
    // Only costs a comparison with the release once online
    OS_LOGW(TAG, "Failed to record which firmware the www image belongs to");
  }
  return writeTable(*tables, beforeTableWrite, beforeRestart);
}

Www::MigrationResult Www::ResumeMigration(BeforeTableWrite beforeTableWrite, BeforeRestart beforeRestart)
{
  auto tables                            = std::make_unique<Tables>();
  const esp_partition_t* staticPartition = nullptr;
  if (auto refused = prepare(*tables, staticPartition)) {
    return *refused;
  }
  std::array<uint8_t, kHeaderSize> header;
  const bool inPlace = esp_partition_read(staticPartition, 0, header.data(), header.size()) == ESP_OK && CheckHeader(header, staticPartition->size) && VerifyPartition(staticPartition);
  if (!inPlace && !VerifyStagedImage(staticPartition->size)) {
    return MigrationResult::NothingStaged;
  }
  OS_LOGI(TAG, "A verified www image is already on flash; resuming the migration");
  return writeTable(*tables, beforeTableWrite, beforeRestart);
}
