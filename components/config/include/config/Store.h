#pragma once

// The config store: where every module's section (config/Section.h) lives, and the operations over all of them.
//
// The store is the NVS partition labelled `cfg`. A hub whose `cfg` cannot be used runs on defaults in RAM and says so,
// and every save fails, so nothing reports a setting as saved that a restart would undo.
// An empty store reads as the defaults, so nothing is written until a value changes.

#include <string>
#include <string_view>

namespace OpenShock::Config {
  /// @brief Opens the store and loads every section. Call once, after Board::Init (section
  ///        defaults read the board) and before anything reads a section.
  void Init();

  /// @brief The partition the config is stored in ("cfg"), or null when it only lives in RAM.
  [[nodiscard]] const char* StorageLabel();

  /// @brief Whether the hub really runs on its stored config: `cfg` is open, every section was read from it, and the
  ///        config was not left behind in the shared `nvs` by a migration that never finished moving it. A read that
  ///        fails counts as no. An empty `cfg` with nothing left behind is a new hub, and usable.
  ///
  ///        For deciding whether to keep a new firmware image: call it after Init, before cancelling the rollback. It
  ///        reads flash under the write lock, and does not check that `cfg` has room for another write.
  [[nodiscard]] bool HasUsableStore();

  /**
   * @brief Erases the whole `cfg` partition, whatever state it is in (a newer NVS format included), and any config a
   *        migration left in the shared `nvs`. Every section then runs on its defaults.
   *
   * @return False when something could not be erased: stored settings, secrets included, may still be on flash.
   * @note A restart after calling this function is HIGHLY recommended.
   */
  [[nodiscard]] bool FactoryReset();

  /// @brief The whole config as one JSON object, one member per section (the jsonconfig serial command, backups).
  ///        Empty when it cannot be rendered (a stored string that is not valid UTF-8), which is logged.
  std::string GetAsJSON(bool withSensitiveData);

  /// @brief Applies a whole-config JSON object. Every section parses first and nothing is saved unless all of them
  ///        accept their part; a section given no member resets to its defaults. The saves themselves are per key
  ///        (NVS has no transactions): if one fails, the sections saved before it keep their new values. A document with
  ///        an escaped NUL character in a string is refused whole, since NVS strings cannot hold one.
  bool SaveFromJSON(std::string_view json);
}  // namespace OpenShock::Config
