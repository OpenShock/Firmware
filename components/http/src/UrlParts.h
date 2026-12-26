#pragma once

// The parts of a URL the HTTP client keys its state on. Pure std C++, so the host tests run it.

#include <algorithm>
#include <string_view>

namespace OpenShock::HTTP::Url {
  /// @brief "https://api.example.com:443/path" -> "api.example.com:443"
  constexpr std::string_view Authority(std::string_view url)
  {
    if (auto scheme = url.find("://"); scheme != std::string_view::npos) {
      url.remove_prefix(scheme + 3);
    }
    return url.substr(0, url.find_first_of("/?#"));
  }

  /// @brief Where the port's colon is in an authority, or npos. In a bracketed IPv6 host ("[2001:db8::1]:443") only a
  ///        colon after the closing bracket starts the port.
  constexpr std::size_t PortColon(std::string_view authority)
  {
    const std::size_t colon   = authority.rfind(':');
    const std::size_t bracket = authority.rfind(']');
    if (colon == std::string_view::npos || (bracket != std::string_view::npos && colon < bracket)) {
      return std::string_view::npos;
    }
    return colon;
  }

  /// @brief "https://api.example.com:443/path" -> "api.example.com"; brackets stay on an IPv6 host.
  constexpr std::string_view Host(std::string_view url)
  {
    const std::string_view authority = Authority(url);
    return authority.substr(0, PortColon(authority));
  }

  constexpr bool IsHttps(std::string_view url)
  {
    constexpr std::string_view kScheme = "https://";
    return url.size() >= kScheme.size() && std::equal(kScheme.begin(), kScheme.end(), url.begin(), [](char a, char b) { return a == (b >= 'A' && b <= 'Z' ? static_cast<char>(b + ('a' - 'A')) : b); });
  }

  /// @brief The port as written, or the scheme's default.
  constexpr std::string_view Port(std::string_view url)
  {
    const std::string_view authority = Authority(url);
    const std::size_t colon          = PortColon(authority);
    if (colon != std::string_view::npos && colon + 1 < authority.size()) {
      return authority.substr(colon + 1);
    }
    return IsHttps(url) ? "443" : "80";
  }

  /// @brief Whether a connection made for `a` can serve `b`: same scheme, host (compared as written) and port.
  constexpr bool SameOrigin(std::string_view a, std::string_view b)
  {
    return IsHttps(a) == IsHttps(b) && Host(a) == Host(b) && Port(a) == Port(b);
  }
}  // namespace OpenShock::HTTP::Url
