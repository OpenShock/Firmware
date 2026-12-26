#include "www/Staging.h"

const char* const TAG = "WwwStaging";

#include "config/Nvs.h"
#include "Hashing.h"
#include "hwutil/PartitionUtils.h"
#include "Logging.h"
#include "www/WwwImage.h"
#include "www/WwwPartition.h"

#include <esp_ota_ops.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <new>
#include <span>

using namespace OpenShock;

namespace {
  constexpr std::size_t kCopyBufferSize = 4096;
  constexpr std::size_t kEraseStep      = 64 * 1024;

  // In the shared nvs, which every partition table has and where 2.0 leaves it alone
  constexpr const char* kStatePartition  = "nvs";
  constexpr const char* kStateNamespace  = "www";
  constexpr const char* kInstalledForKey = "for";

  static_assert(kFirstChunkMin >= Www::kHeaderSize, "the first-chunk check needs the whole header");

  bool copyImage(const esp_partition_t* source, const esp_partition_t* destination, std::size_t size)
  {
    std::unique_ptr<uint8_t[]> buffer(new (std::nothrow) uint8_t[kCopyBufferSize]);  // before the first erase
    if (buffer == nullptr) {
      OS_LOGE(TAG, "Failed to allocate the copy buffer");
      return false;
    }
    std::size_t erasedTo = 0;
    for (std::size_t offset = 0; offset < size;) {
      const std::size_t length = std::min(kCopyBufferSize, size - offset);
      if (esp_partition_read(source, offset, buffer.get(), length) != ESP_OK) {
        OS_LOGE(TAG, "Failed to read the staged www image");
        return false;
      }
      while (erasedTo < offset + length) {
        const std::size_t eraseLength = std::min(kEraseStep, static_cast<std::size_t>(destination->size) - erasedTo);
        if (eraseLength == 0 || esp_partition_erase_range(destination, erasedTo, eraseLength) != ESP_OK) {
          OS_LOGE(TAG, "Failed to erase %s at offset %zu", destination->label, erasedTo);
          return false;
        }
        erasedTo += eraseLength;
      }
      if (esp_partition_write(destination, offset, buffer.get(), length) != ESP_OK) {
        OS_LOGE(TAG, "Failed to write %s", destination->label);
        return false;
      }
      offset += length;
    }
    return true;
  }

  struct Staged {
    std::size_t size;
    std::array<uint8_t, 32> sha256;
  };

  // The valid image in `staging`, mapped just once and only as far as it may reach: the whole slot is 1.6 MB, of
  // which the original ESP32 cannot map much more than that at a time
  std::optional<Staged> inspect(const esp_partition_t* staging, std::size_t capacity)
  {
    Www::Partition mapped;
    if (!mapped.mount(staging, capacity)) {
      return std::nullopt;
    }
    const std::span<const uint8_t> bytes = mapped.image().Bytes();
    Staged staged {.size = bytes.size(), .sha256 = {}};
    if (!SHA256::compute(bytes.data(), bytes.size(), staged.sha256)) {
      return std::nullopt;
    }
    return staged;
  }
}  // namespace

bool Www::HasStagedImage(std::size_t capacity)
{
  const esp_partition_t* staging = esp_ota_get_next_update_partition(nullptr);
  std::array<uint8_t, kHeaderSize> header;
  return staging != nullptr && esp_partition_read(staging, 0, header.data(), header.size()) == ESP_OK && CheckHeader(header, capacity).has_value();
}

bool Www::VerifyStagedImage(std::size_t capacity)
{
  return HasStagedImage(capacity) && inspect(esp_ota_get_next_update_partition(nullptr), capacity).has_value();
}

bool Www::StageImage(HTTP::Client& client, std::string_view url, const uint8_t (&sha256)[32], std::size_t capacity)
{
  const esp_partition_t* staging = esp_ota_get_next_update_partition(nullptr);
  if (staging == nullptr) {
    OS_LOGE(TAG, "No inactive OTA partition is available to stage the www image");
    return false;
  }

  auto isWanted = [&](const std::optional<Staged>& staged) {
    return staged && memcmp(staged->sha256.data(), sha256, sizeof(sha256)) == 0;
  };
  if (HasStagedImage(capacity) && isWanted(inspect(staging, capacity))) {
    OS_LOGI(TAG, "The www image is already staged");
    return true;
  }

  auto noProgress = [](std::size_t, std::size_t, float) -> bool {
    return true;
  };
  auto checkHeader = [capacity](std::span<const uint8_t> chunk) -> bool {
    auto header = CheckHeader(chunk, capacity);
    if (!header) {
      OS_LOGE(TAG, "The download is not a usable www image (%s)", ParseErrorName(header.error()));
      return false;
    }
    return true;
  };
  if (!FlashPartitionFromUrl(client, staging, url, sha256, noProgress, checkHeader)) {
    OS_LOGE(TAG, "Failed to download the www image into the staging partition");
    return false;
  }
  if (!isWanted(inspect(staging, capacity))) {
    OS_LOGE(TAG, "The staged www image is not valid or is not the one asked for");
    return false;
  }
  return true;
}

bool Www::InstallStagedImage(const esp_partition_t* destination)
{
  const esp_partition_t* staging = esp_ota_get_next_update_partition(nullptr);
  if (staging == nullptr || destination == nullptr) {
    return false;
  }
  const auto staged = inspect(staging, destination->size);
  if (!staged) {
    return false;
  }

  OS_LOGI(TAG, "Writing the verified www image over %s (0x%06x)", destination->label, static_cast<unsigned>(destination->address));
  std::array<uint8_t, 32> written;
  if (!copyImage(staging, destination, staged->size) || !HashPartitionRange(destination, staged->size, written)) {
    return false;
  }
  if (written != staged->sha256) {
    OS_LOGE(TAG, "The www image does not read back as written");
    return false;
  }
  return true;
}

Www::RestoreResult Www::RestoreFromStaging()
{
  const esp_partition_t* partition = FindPartition();
  if (partition == nullptr || VerifyPartition(partition)) {
    return RestoreResult::NotNeeded;
  }
  if (!HasStagedImage(partition->size)) {
    return RestoreResult::NothingStaged;
  }
  OS_LOGW(TAG, "The www partition holds no valid image; restoring it from the staged one");
  return InstallStagedImage(partition) ? RestoreResult::Restored : RestoreResult::Failed;
}

std::optional<std::string> Www::InstalledFor()
{
  auto handle = Config::Nvs::Handle::OpenForLoad(kStatePartition, kStateNamespace);
  std::string version;
  if (!handle || !Config::Nvs::Load(*handle, kInstalledForKey, version, "")) {
    return std::nullopt;
  }
  return version;
}

bool Www::SetInstalledFor(std::string_view version)
{
  if (InstalledFor() == version) {
    return true;
  }
  auto handle = Config::Nvs::Handle::Open(kStatePartition, kStateNamespace, true);
  return handle && handle->SetStr(kInstalledForKey, version) && handle->Commit();
}
