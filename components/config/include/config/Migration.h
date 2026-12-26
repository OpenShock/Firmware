#pragma once

// The config half of the 1.x -> 2.x storage migration (docs/STORAGE.md): retype the 1.x littlefs `config` partition
// as the `cfg` NVS store, in place. Run by the storage migration task (migration/StorageMigration.h).
//
// What happens around it is Store's: before it, a 1.x hub keeps its config (imported from the 1.x file) in the shared
// `nvs`; on the first boot after it, Store checks that copy, erases the littlefs left in `cfg` and moves the config
// over.

#include <cstdint>

namespace OpenShock::Config {
  enum class MigrationResult {
    NotNeeded,  // the table already has `cfg`
    Refused,    // not now: no 1.x `config` partition, the table could not be read or written, too soon or too often
                // tried, or the config is not known to be in the shared nvs (retyping would lose it)
  };

  /// @brief Retypes the 1.x `config` partition as `cfg` and restarts. Returns when the table on flash is still, or
  ///        again, the old one; NVS is then up again.
  ///
  /// Every attempt that gets as far as the table write is counted in the shared nvs first. A failed one is only
  /// repeated after the hub has been up for a while, longer each time, and never more than kMaxCfgAttempts times, since
  /// each opens the window below again. A factory reset clears the count.
  ///
  /// Requires everything that uses NVS or the partition API outside the config store to be stopped: it closes NVS
  /// for the table write. A power cut between the erase and the write of the table sector bricks the hub until the
  /// table is reflashed over USB (docs/STORAGE.md, Recovery).
  MigrationResult MigrateToCfgPartition();

  inline constexpr uint8_t kMaxCfgAttempts         = 5;
  inline constexpr uint32_t kCfgAttemptBackoffSecs = 9 * 60;  // times the attempts made; under the task's 10 min retry
}  // namespace OpenShock::Config
