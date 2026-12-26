#pragma once

// How often the storage migration may try to rewrite the partition table. Every try that reaches flash risks the
// erase-to-write window (docs/STORAGE.md, Recovery) and may end in a restart, so a table that never sticks must not
// turn into a reboot loop: tries are counted across restarts, the next one waits for the hub to have been up for a while,
// and after the last one the hub stays on the table it has until someone asks (`migrate now`) or a new firmware runs.

#include <cstdint>
#include <optional>
#include <string_view>

namespace OpenShock::Migration::TableAttempts {
  enum class Step : uint8_t {
    Config,
    Www,
  };

  inline constexpr uint8_t kMax = 3;

  /// @brief How long (ms) the hub must have been up before the next try, given how many were made; nullopt when none
  ///        is left.
  constexpr std::optional<int64_t> UptimeBeforeNext(uint8_t made)
  {
    constexpr int64_t kDelays[kMax] = {0, 10 * 60'000, 60 * 60'000};
    if (made >= kMax) {
      return std::nullopt;
    }
    return kDelays[made];
  }

  /// @brief How many tries `firmware` has made at `step`; nullopt when that cannot be read. Another firmware's tries
  ///        do not count.
  [[nodiscard]] std::optional<uint8_t> Made(Step step, std::string_view firmware);

  /// @brief Records the count. A try whose record fails must not be made: nothing would bound it.
  [[nodiscard]] bool Record(Step step, uint8_t made, std::string_view firmware);

  /// @brief Forgets every count, once the migration is complete.
  void Clear();
}  // namespace OpenShock::Migration::TableAttempts
