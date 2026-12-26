#include "captiveportal/HttpParams.h"

#include "Convert.h"
#include "StringHelpers.h"
#include "util/HexUtils.h"

#include <cstddef>
#include <utility>

using namespace OpenShock;
using namespace OpenShock::CaptivePortal;

// Fails with ParamError::Invalid for a NUL, encoded ("%00") or literal (a raw body can carry one): either would silently
// truncate the value at every c_str() use, e.g. save a password WiFi then only sees part of.
[[nodiscard]] static std::expected<std::string, ParamError> urlDecode(std::string_view s)
{
  std::string out;
  out.reserve(s.size());
  for (std::size_t i = 0; i < s.size(); ++i) {
    char c = s[i];
    if (c == '+') {
      out += ' ';
      continue;
    }
    if (c == '\0') {
      return std::unexpected(ParamError::Invalid);
    }
    // A '%' without two hex digits after it is kept as-is.
    if (c == '%' && i + 2 < s.size()) {
      if (auto decoded = HexUtils::TryParseHexPair(s[i + 1], s[i + 2])) {
        if (*decoded == 0) {
          return std::unexpected(ParamError::Invalid);
        }
        out += static_cast<char>(*decoded);
        i += 2;
        continue;
      }
    }
    out += c;
  }
  return out;
}

std::expected<std::string, ParamError> CaptivePortal::getParam(std::string_view params, std::string_view key)
{
  while (!params.empty()) {
    auto [pair, rest]  = StringSplitByFirst(params, '&');
    auto [name, value] = StringSplitByFirst(pair, '=');  // A pair without '=' has an empty value
    if (StringIEquals(name, key)) {
      return urlDecode(value);
    }
    params = rest;
  }
  return std::unexpected(ParamError::Missing);
}

bool CaptivePortal::getOptionalParam(std::string_view params, std::string_view key, std::optional<std::string>& out)
{
  out.reset();
  auto value = getParam(params, key);
  if (!value) {
    return value.error() == ParamError::Missing;
  }
  out = std::move(*value);
  return true;
}

std::optional<bool> CaptivePortal::parseBool(std::string_view str)
{
  if (str == "1") {
    return true;
  }
  if (str == "0") {
    return false;
  }
  return Convert::ToBool(str);
}
