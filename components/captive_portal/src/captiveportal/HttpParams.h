#pragma once

#include <expected>
#include <optional>
#include <string>
#include <string_view>

// Parsing of URL-encoded parameters (query strings and form bodies). No esp_http_server here, so it is host-tested.
namespace OpenShock::CaptivePortal {
  enum class ParamError {
    Missing,
    Invalid,  // present, but not decodable (a NUL) or not a valid value
  };

  /// @brief The decoded value of `key` in "k1=v1&k2=v2". Keys are matched case-insensitively, as httpd does. Parsed in
  ///        place, with no limit on the value's length: a value too long for its purpose is for the caller to refuse.
  [[nodiscard]] std::expected<std::string, ParamError> getParam(std::string_view params, std::string_view key);

  /// @brief An optional parameter: false only when it is present but invalid. `out` is empty when it is missing.
  [[nodiscard]] bool getOptionalParam(std::string_view params, std::string_view key, std::optional<std::string>& out);

  // The web UI sends booleans as "1"/"0"; "true"/"false" are accepted too.
  [[nodiscard]] std::optional<bool> parseBool(std::string_view str);
}  // namespace OpenShock::CaptivePortal
