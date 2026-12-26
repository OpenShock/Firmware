#include "hwutil/PartitionUtils.h"

const char* const TAG = "PartitionUtils";

#include "Hashing.h"
#include "http/HTTPRequestManager.h"
#include "Logging.h"

#include "Temporal.h"
#include "util/HexUtils.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>

// Erased ahead of the data in steps of this much. Erasing the whole partition up front kept the flash cache off for
// seconds, starving the idle tasks into the task watchdog; one step of this size takes well under a second.
static constexpr std::size_t kEraseStep = 64 * 1024;

// The largest image takes the whole budget at some 2 KB/s; a server that stops sending is given up on much sooner.
static constexpr uint32_t kDownloadTimeoutMs = 15 * 60'000;
static constexpr uint32_t kStallTimeoutMs    = 30'000;

// Heap, not the caller's stack
static constexpr std::size_t kReadBufferSize = 4096;

const esp_partition_t* OpenShock::FindStaticPartition()
{
  return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "static0");
}

bool OpenShock::TryGetPartitionHash(const esp_partition_t* partition, char (&hash)[65])
{
  uint8_t buffer[32];
  esp_err_t err = esp_partition_get_sha256(partition, buffer);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to get partition hash: %s", esp_err_to_name(err));
    return false;
  }

  // Copy the hash to the output buffer
  HexUtils::ToHex<32>(buffer, hash, false);

  return true;
}

bool OpenShock::HashPartitionRange(const esp_partition_t* partition, std::size_t length, std::array<uint8_t, 32>& digest)
{
  std::unique_ptr<uint8_t[]> buffer(new (std::nothrow) uint8_t[kReadBufferSize]);
  OpenShock::SHA256 sha256;
  if (buffer == nullptr || !sha256.begin()) {
    OS_LOGE(TAG, "Failed to set up hashing partition %s", partition->label);
    return false;
  }
  for (std::size_t offset = 0; offset < length;) {
    const std::size_t step = std::min(kReadBufferSize, length - offset);
    if (esp_err_t err = esp_partition_read(partition, offset, buffer.get(), step); err != ESP_OK) {
      OS_LOGE(TAG, "Failed to read partition %s back: %s", partition->label, esp_err_to_name(err));
      return false;
    }
    if (!sha256.update(buffer.get(), step)) {
      OS_LOGE(TAG, "Failed to hash partition %s", partition->label);
      return false;
    }
    offset += step;
  }
  return sha256.finish(digest);
}

bool OpenShock::FlashPartitionFromUrl(
  HTTP::Client& client,
  const esp_partition_t* partition,
  std::string_view remoteUrl,
  const uint8_t (&remoteHash)[32],
  Util::FunctionRef<bool(std::size_t, std::size_t, float)> progressCallback,
  std::optional<Util::FunctionRef<bool(std::span<const uint8_t>)>> firstChunkCheck
)
{
  OpenShock::SHA256 sha256;
  if (!sha256.begin()) {
    OS_LOGE(TAG, "Failed to initialize SHA256 hash");
    return false;
  }

  std::size_t contentLength  = 0;
  std::size_t contentWritten = 0;
  std::size_t erasedTo       = 0;
  int64_t lastProgress       = 0;

  // The start of the body, held back until there is enough of it for firstChunkCheck to judge
  std::array<uint8_t, kFirstChunkMin> head;
  std::size_t headLength = 0;
  bool headAccepted      = !firstChunkCheck.has_value();

  auto sizeValidator = [partition, &contentLength, progressCallback, &lastProgress](std::size_t size) -> bool {
    if (size > partition->size) {
      OS_LOGE(TAG, "Remote partition binary is too large");
      return false;
    }

    // Erased incrementally by writeOut, just ahead of the data
    contentLength = size;

    lastProgress = OpenShock::millis();
    progressCallback(0, contentLength, 0.0f);

    return true;
  };

  // Writes the next piece of the image, in order, at contentWritten
  auto writeOut = [partition, &sha256, &contentWritten, &erasedTo](std::span<const uint8_t> chunk) -> bool {
    // Content-Length was checked up front; a chunked body is only bounded here
    if (chunk.size() > partition->size - contentWritten) {
      OS_LOGE(TAG, "The image is larger than the partition");
      return false;
    }

    while (erasedTo < contentWritten + chunk.size()) {
      // The step is a multiple of the erase size, and partitions end on an erase-size boundary
      std::size_t eraseLength = std::min<std::size_t>(kEraseStep, partition->size - erasedTo);
      if (eraseLength == 0 || esp_partition_erase_range(partition, erasedTo, eraseLength) != ESP_OK) {
        OS_LOGE(TAG, "Failed to erase partition at offset %zu", erasedTo);
        return false;
      }
      erasedTo += eraseLength;
    }

    if (esp_partition_write(partition, contentWritten, chunk.data(), chunk.size()) != ESP_OK) {
      OS_LOGE(TAG, "Failed to write to partition");
      return false;
    }

    if (!sha256.update(chunk.data(), chunk.size())) {
      OS_LOGE(TAG, "Failed to update SHA256 hash");
      return false;
    }

    contentWritten += chunk.size();
    return true;
  };

  auto dataWriter = [&](std::size_t offset, const uint8_t* data, std::size_t length) -> bool {
    (void)offset;
    std::span<const uint8_t> chunk(data, length);

    if (!headAccepted) {
      const std::size_t take = std::min(head.size() - headLength, chunk.size());
      std::copy_n(chunk.begin(), take, head.begin() + headLength);
      headLength += take;
      if (headLength < head.size()) {
        return true;
      }
      // Before the first erase: a refused image leaves the partition as it was
      if (!(*firstChunkCheck)(head)) {
        OS_LOGE(TAG, "The download is not what the partition takes; nothing was erased");
        return false;
      }
      headAccepted = true;
      if (!writeOut(head)) {
        return false;
      }
      chunk = chunk.subspan(take);
    }

    if (!chunk.empty() && !writeOut(chunk)) {
      return false;
    }

    int64_t now = OpenShock::millis();
    if (now - lastProgress >= 500) {  // Send progress every 500ms
      lastProgress = now;
      // A chunked body has no Content-Length to measure against
      progressCallback(contentWritten, contentLength, contentLength > 0 ? static_cast<float>(contentWritten) / static_cast<float>(contentLength) : 0.0f);
    }

    return true;
  };

  // Start streaming binary to app partition.
  auto appBinaryResponse = client.Download(
    remoteUrl,
    {
      {"Accept", "application/octet-stream"}
  },
    sizeValidator,
    dataWriter,
    std::array<uint16_t, 1> {200},
    kDownloadTimeoutMs,
    kStallTimeoutMs
  );
  if (appBinaryResponse.result != OpenShock::HTTP::RequestResult::Success) {
    OS_LOGE(TAG, "Failed to download remote partition binary: %s [%d]", appBinaryResponse.ResultToString(), appBinaryResponse.code);
    return false;
  }
  if (!headAccepted) {
    OS_LOGE(TAG, "The download is too short to be an image; nothing was erased");
    return false;
  }

  progressCallback(contentWritten, contentWritten, 1.0f);
  OS_LOGD(TAG, "Wrote %zu bytes to partition", contentWritten);

  std::array<uint8_t, 32> localHash;
  if (!sha256.finish(localHash)) {
    OS_LOGE(TAG, "Failed to finish SHA256 hash");
    return false;
  }

  // Compare hashes.
  if (memcmp(localHash.data(), remoteHash, 32) != 0) {
    OS_LOGE(TAG, "Downloaded binary hash mismatch");
    return false;
  }

  // That was the hash of what arrived; the flash must hold the same
  if (!HashPartitionRange(partition, contentWritten, localHash)) {
    return false;
  }
  if (memcmp(localHash.data(), remoteHash, 32) != 0) {
    OS_LOGE(TAG, "Partition %s does not read back as written", partition->label);
    return false;
  }

  return true;
}
