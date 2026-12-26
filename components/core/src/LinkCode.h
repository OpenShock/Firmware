#pragma once

#include <algorithm>
#include <string_view>

namespace OpenShock::LinkCode {
  /// @brief Whether an account link code holds only ASCII letters and digits, so it is safe in a request path.
  constexpr bool HasValidCharacters(std::string_view code)
  {
    return std::ranges::all_of(code, [](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); });
  }
}  // namespace OpenShock::LinkCode
