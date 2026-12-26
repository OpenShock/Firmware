#pragma once

// What the update task remembers across firmwares, in the shared `nvs` partition (which every firmware and partition
// table keeps): the version it last selected, and the version that was rolled back.

#include <optional>
#include <string>
#include <string_view>

namespace OpenShock::UpdateHistory {
  /// @brief The version an install selected, or was about to. Empty when none is outstanding; nullopt when it cannot
  ///        be read.
  [[nodiscard]] std::optional<std::string> Target();
  [[nodiscard]] bool SetTarget(std::string_view version);

  /// @brief The version that was rolled back last; empty when none was or it cannot be read.
  [[nodiscard]] std::string Failed();
  [[nodiscard]] bool SetFailed(std::string_view version);
}  // namespace OpenShock::UpdateHistory
