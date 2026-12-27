#pragma once

// The config half of the 1.x -> 2.x storage migration (docs/STORAGE.md): retype the 1.x littlefs `config` partition
// as the `cfg` NVS store, in place. Run by the storage migration task (migration/StorageMigration.h).
//
// What happens around it is Store's: before it, a 1.x hub keeps its config (imported from the 1.x file) in the shared
// `nvs`; on the first boot after it, Store checks that copy, erases the littlefs left in `cfg` and moves the config
// over.

#include "util/FunctionRef.h"

namespace OpenShock::Config {
  enum class MigrationResult {
    NotNeeded,  // the table already has `cfg`
    Refused,    // not now: no 1.x `config` partition, the table could not be read or written, `beforeTableWrite` said
                // no, or the config is not known to be in the shared nvs (retyping would lose it)
  };

  /// @brief Called right before the partition table is written, once nothing else can refuse the migration and with
  ///        the shared nvs still open. Returning false calls the write off.
  using BeforeTableWrite = Util::FunctionRef<bool()>;

  /// @brief Called right before the restart onto the new table, with the shared nvs open again and the config writable,
  ///        so that what must outlive the restart can still be stored. May hold the restart back; what is stored
  ///        meanwhile moves to `cfg` with the rest.
  using BeforeRestart = Util::FunctionRef<void()>;

  /// @brief Retypes the 1.x `config` partition as `cfg` and restarts. Returns when the table on flash is still, or
  ///        again, the old one; NVS is then up again.
  ///
  /// Every table write opens the window below again. How often it may be tried is the caller's to bound and count, in
  /// `beforeTableWrite` (the storage migration task's TableAttempts.h).
  ///
  /// Requires everything that uses NVS or the partition API outside the config store to be stopped: it closes NVS
  /// for the table write. A power cut between the erase and the write of the table sector bricks the hub until the
  /// table is reflashed over USB (docs/STORAGE.md, Recovery).
  MigrationResult MigrateToCfgPartition(BeforeTableWrite beforeTableWrite, BeforeRestart beforeRestart);
}  // namespace OpenShock::Config
