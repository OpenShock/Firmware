#pragma once

#include "util/FunctionRef.h"

#include <esp_partition.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace OpenShock {
  namespace HTTP {
    class Client;
  }

  /// @brief The littlefs `static0` partition that holds the captive portal's assets on the 1.x partition layout, or null
  ///        on the www layout (which has the flat `www` image instead, www/WwwPartition.h). 1.x compatibility.
  const esp_partition_t* FindStaticPartition();

  bool TryGetPartitionHash(const esp_partition_t* partition, char (&hash)[65]);

  /// @brief SHA-256 of the first `length` bytes of `partition`, read back from flash.
  [[nodiscard]] bool HashPartitionRange(const esp_partition_t* partition, std::size_t length, std::array<uint8_t, 32>& digest);

  /// @brief How much of the start of a download FlashPartitionFromUrl collects for its firstChunkCheck.
  inline constexpr std::size_t kFirstChunkMin = 64;

  /// @brief Streams `remoteUrl` into `partition`, erasing just ahead of the data, and checks the SHA-256 of what was
  ///        downloaded, and then of what reads back from flash, against `remoteHash`.
  /// @param progressCallback Invoked with (written, total, fraction) while flashing; only used during this call, never stored.
  /// @param firstChunkCheck Invoked with the first kFirstChunkMin bytes of the body before anything is erased. When it
  ///        returns false, or the body is shorter than that, the partition is left untouched, so a download that is not
  ///        the kind of image the partition takes (a littlefs image for a www partition, say) never destroys what is
  ///        there. Only used during this call, never stored.
  bool FlashPartitionFromUrl(
    HTTP::Client& client,
    const esp_partition_t* partition,
    std::string_view remoteUrl,
    const uint8_t (&remoteHash)[32],
    Util::FunctionRef<bool(std::size_t, std::size_t, float)> progressCallback,
    std::optional<Util::FunctionRef<bool(std::span<const uint8_t>)>> firstChunkCheck = std::nullopt
  );
}  // namespace OpenShock
