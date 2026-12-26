#pragma once

// Putting a www image on the partition the portal is served from without ever depending on the network once that
// partition has been touched: the image is downloaded into the inactive OTA slot and verified there, then copied. A
// copy that is cut short leaves an image that does not parse, and RestoreFromStaging() finishes it on the next boot.
//
// Only call these from a firmware that has validated itself: until then the inactive slot is the one to roll back to.
// All of them need the OTA flash-write lock held.

#include <esp_partition.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace OpenShock::HTTP {
  class Client;
}

namespace OpenShock::Www {
  /// @brief Whether the inactive OTA slot starts with the header of a www image of at most `capacity` bytes. A cheap
  ///        look, not a validation.
  [[nodiscard]] bool HasStagedImage(std::size_t capacity);

  /// @brief Whether the inactive OTA slot holds a valid www image of at most `capacity` bytes.
  [[nodiscard]] bool VerifyStagedImage(std::size_t capacity);

  /// @brief Downloads the www image at `url` into the inactive OTA slot and checks it against `sha256`, and that it
  ///        parses and fits in `capacity`. An image already staged with that hash is not downloaded again.
  [[nodiscard]] bool StageImage(HTTP::Client& client, std::string_view url, const uint8_t (&sha256)[32], std::size_t capacity);

  /// @brief Copies the staged image over `destination` and verifies the copy. The staged image is verified first, so
  ///        `destination` is untouched when there is none.
  [[nodiscard]] bool InstallStagedImage(const esp_partition_t* destination);

  enum class RestoreResult : uint8_t {
    NotNeeded,      // no `www` partition, or it holds a valid image
    NothingStaged,  // `www` holds no valid image and neither does the inactive slot
    Restored,
    Failed,
  };
  /// @brief Finishes an install that was cut short: when `www` holds no valid image and the inactive slot does, copies
  ///        it over. Needs no network. The captive portal must be closed when HasStagedImage() says it may write.
  [[nodiscard]] RestoreResult RestoreFromStaging();

  /// @brief The firmware version the image on the portal partition was installed for, recorded before the image is
  ///        written. Empty when never recorded; nullopt when it cannot be read.
  ///
  /// A running firmware that finds another version here has a portal that is not its own (a failed or rolled back
  /// update), and one that may be half written.
  [[nodiscard]] std::optional<std::string> InstalledFor();
  [[nodiscard]] bool SetInstalledFor(std::string_view version);
}  // namespace OpenShock::Www
