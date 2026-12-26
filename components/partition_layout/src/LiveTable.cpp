#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "partition_layout/LiveTable.h"

const char* const TAG = "PartitionTable";

#include "Logging.h"

#include <esp_flash.h>
#include <esp_flash_partitions.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>

#include <memory>
#include <new>

using namespace OpenShock;

namespace {
  constexpr TickType_t kRetryDelay = pdMS_TO_TICKS(1'000);

  class LiveFlash final : public PartitionTable::TableFlash {
  public:
    explicit LiveFlash(const esp_partition_t* pt)
      : m_pt(pt)
    {
    }

    bool Read(PartitionTable::Bytes& out) override { return PartitionTable::ReadLiveBytes(out); }

    // Through the OTA path, which lifts the dangerous-write protection for that one sector, erases it and verifies the
    // written table
    bool Write(const PartitionTable::Bytes& table) override
    {
      esp_ota_handle_t handle = 0;
      // ---- From the erase in esp_ota_begin until esp_ota_write completes, a power cut leaves no partition table ----
      esp_err_t err = esp_ota_begin(m_pt, ESP_PARTITION_TABLE_MAX_LEN, &handle);
      if (err == ESP_OK) {
        err = esp_ota_write(handle, table.data(), ESP_PARTITION_TABLE_MAX_LEN);
        // ---- The table is whole again from here ----
        esp_err_t endErr = esp_ota_end(handle);
        if (err == ESP_OK) {
          err = endErr;
        }
      }
      if (err != ESP_OK) {
        OS_LOGE(TAG, "Failed to write the partition table: %s. Do not unplug the hub.", esp_err_to_name(err));
        return false;
      }
      return true;
    }

    void Wait() override { vTaskDelay(kRetryDelay); }

  private:
    const esp_partition_t* m_pt;
  };
}  // namespace

bool PartitionTable::ReadLiveBytes(Bytes& out)
{
  esp_err_t err = esp_flash_read(nullptr, out.data(), ESP_PRIMARY_PARTITION_TABLE_OFFSET, out.size());
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to read the partition table: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

PartitionTable::ReplaceResult PartitionTable::Replace(const Bytes& next, const Bytes& live)
{
  // Allocated before anything is erased
  std::unique_ptr<Bytes> scratch(new (std::nothrow) Bytes);
  if (scratch == nullptr) {
    OS_LOGE(TAG, "Not enough memory to replace the partition table");
    return ReplaceResult::Untouched;
  }

  const esp_partition_t* pt = nullptr;
  esp_err_t err             = esp_partition_register_external(nullptr, ESP_PRIMARY_PARTITION_TABLE_OFFSET, ESP_PARTITION_TABLE_SIZE, "pt", ESP_PARTITION_TYPE_PARTITION_TABLE, ESP_PARTITION_SUBTYPE_PARTITION_TABLE_PRIMARY, &pt);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register the partition table region: %s", esp_err_to_name(err));
    return ReplaceResult::Untouched;
  }

  LiveFlash flash(pt);
  const ReplaceResult result = Replace(flash, next, live, *scratch);
  if (result != ReplaceResult::Written) {
    OS_LOGE(TAG, "The partition table on flash is the old one");
  }
  (void)esp_partition_deregister_external(pt);  // so that another attempt can register it again
  return result;
}
