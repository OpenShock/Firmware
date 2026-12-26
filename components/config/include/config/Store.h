#pragma once

// The config store: where every module's section (config/Section.h) lives, and the operations over all of them.
//
// The store is the NVS partition labelled `cfg` (2.x partition layouts). On the 1.x layout, which has no `cfg`,
// the same namespaces live in the shared `nvs` partition until the layout migration creates `cfg`; the first boot
// that finds both moves them over, verifies the copy and wipes the shared one.
//
// The `root` namespace is the store's own: `schema` (u8) marks a store that has been filled, and `legacy` (blob) says
// from what. An unmarked store is filled from the 1.x littlefs config file when the hub has one, else from every
// section's defaults; as long as the 1.x partition is there, a file that changed since (a rollback to 1.x) is imported
// again. A store from an early 2.x build has no `legacy`; it is kept as it is, unless it holds nothing but the defaults.
//
// Nothing is ever erased, reformatted or marked on a guess. When a partition does not read, or the 1.x file is there
// but cannot be imported, the hub runs on defaults in RAM, saves nothing (every setter fails) and tries again on the
// next boot; a factory reset is the way out if that never succeeds.

#include <string>
#include <string_view>

namespace OpenShock::Config {
  /// @brief Picks and opens the store, moves or imports what needs it, then loads every section. Call once, after
  ///        Board::Init (section defaults read the board) and before anything reads a section or uses NVS: this also
  ///        brings up the shared `nvs` partition, since only the store knows whether that may be reformatted.
  void Init();

  /// @brief The partition the config is stored in ("cfg", "nvs" on the 1.x layout), or null when it only lives in RAM
  ///        and nothing can be saved.
  [[nodiscard]] const char* StorageLabel();

  /// @brief Whether the config has made it to where firmware 2.0 looks for it: the store is `cfg`, its marker reads back
  ///        now, and every section is known to be on flash as the hub runs it. While this is false a 2.0 update would
  ///        start from the defaults. Reads flash and waits for a save in progress; not for use inside a config update.
  [[nodiscard]] bool IsMigrationComplete();

  /**
   * @brief Resets every section to its defaults: erases every partition that holds a copy of the config (the store,
   *        the shared `nvs`, the 1.x littlefs) and writes the defaults. Works without a usable store too.
   *
   * @return False when settings may still be on flash.
   * @note A restart after calling this function is HIGHLY recommended.
   */
  [[nodiscard]] bool FactoryReset();

  /// @brief The whole config as one JSON object, one member per section (the jsonconfig serial command, backups).
  ///        Empty when a stored string is not valid UTF-8.
  std::string GetAsJSON(bool withSensitiveData);

  /// @brief Applies a whole-config JSON object. Every section parses first and nothing is saved unless all of them
  ///        accept their part; a section given no member resets to its defaults. The saves themselves are per key
  ///        (NVS has no transactions): if one fails, the sections saved before it keep their new values.
  bool SaveFromJSON(std::string_view json);
}  // namespace OpenShock::Config
