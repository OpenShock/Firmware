#pragma once

#include "util/IPv4Utils.h"

#include <string_view>

namespace OpenShock::RFC8908 {
  /// @brief Whether a Host header value names another host: anything but an IP literal, optionally with a port. On the
  ///        AP our own pages are always requested by IP, so a name is one the wildcard DNS server sent here.
  constexpr bool IsForeignHostValue(std::string_view host)
  {
    if (!host.empty() && host.front() == '[') {
      return false;  // IPv6 literal
    }
    return !IPv4Utils::IsDottedDecimal(host.substr(0, host.find(':')));
  }
}  // namespace OpenShock::RFC8908
