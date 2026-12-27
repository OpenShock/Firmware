#pragma once

// The www half of the 1.x -> 2.x storage migration (docs/STORAGE.md): turn the 1.x littlefs `static0` partition into
// the `www` partition, in place. Run by the storage migration task (migration/StorageMigration.h).
//
// The order keeps the portal recoverable at every step. The www image is staged and verified in the inactive OTA slot
// while static0 keeps serving the 1.x portal; then the table is changed; only the next boot, on the new table, copies
// the image over the old littlefs (Www::RestoreFromStaging). A table write that fails therefore costs nothing, and a
// power cut anywhere after staging resumes without the network.

#include "util/FunctionRef.h"

#include <cstdint>
#include <string_view>

namespace OpenShock::HTTP {
  class Client;
}

namespace OpenShock::Www {
  enum class MigrationResult {
    NotNeeded,      // the table already has `www`
    NothingStaged,  // ResumeMigration only: no www image on flash yet, one has to be downloaded
    Refused,        // no 1.x littlefs `static0` partition, or the table could not be read
    Failed,         // the image did not download or verify, or the table write could not start; static0 is untouched
  };

  /// @brief Called right before the partition table is written. Returning false calls the write off.
  using BeforeTableWrite = Util::FunctionRef<bool()>;

  /// @brief Called right before the restart, with NVS open again and the config writable, so that what must outlive the
  ///        restart can still be stored. May hold the restart back.
  using BeforeRestart = Util::FunctionRef<void()>;

  /// @brief Stages the www image at `url`, checked against `sha256` (the release's `staticfs` artifact hash), then
  ///        retypes `static0` as `www` and restarts. Returns only when the table on flash was not touched.
  ///
  /// Records the image as installed for `version`, the running firmware's. Needs the OTA flash-write lock held. A power
  /// cut between the erase and the write of the table sector bricks the hub until the table is reflashed over USB
  /// (docs/STORAGE.md, Recovery).
  MigrationResult MigrateToWwwPartition(HTTP::Client& client, std::string_view url, const uint8_t (&sha256)[32], std::string_view version, BeforeTableWrite beforeTableWrite, BeforeRestart beforeRestart);

  /// @brief Finishes a migration that was cut short once a valid www image was on flash (staged, or already in static0):
  ///        retypes `static0` and restarts, without the network.
  MigrationResult ResumeMigration(BeforeTableWrite beforeTableWrite, BeforeRestart beforeRestart);
}  // namespace OpenShock::Www
