#pragma once

#include <string_view>

namespace OpenShock::CaptivePortal {
  /// @brief Whether a request that changes something, or opens a WebSocket, may come from the web origin `origin`
  ///        (the Origin header's value).
  ///
  /// Browsers let any page post a form or open a WebSocket to any host, so the Origin header is the only thing telling
  /// the portal's own page apart from another site loaded on the same client. Allowed: the page's own origin ("http://"
  /// plus the `host` it asked for, which the Host check has already confined to an IP literal; empty if the request had
  /// none), and a loopback origin (the frontend dev server, which talks to the hub from localhost). "null" (sandboxed
  /// frames, files) is refused. Requests without the header don't come from a browser page and are not asked about here.
  constexpr bool IsAllowedOriginValue(std::string_view origin, std::string_view host)
  {
    constexpr std::string_view kScheme = "http://";
    if (!origin.starts_with(kScheme)) {
      return false;
    }
    origin.remove_prefix(kScheme.size());

    std::string_view name = origin.substr(0, origin.find(':'));
    if (name == "localhost" || name == "127.0.0.1") {
      return true;
    }

    return !host.empty() && origin == host;
  }
}  // namespace OpenShock::CaptivePortal
