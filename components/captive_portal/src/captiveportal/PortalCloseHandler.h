#pragma once

#include <esp_http_server.h>

namespace OpenShock::CaptivePortal {
  /// @brief POST /api/portal/close: the user finished setup, so close the portal once the hub is online.
  ///
  /// Without a working RF transmitter the portal stays open (PortalPolicy), so the request is refused with a 503
  /// `RfUnavailable` and not remembered. That can also be brief, while the RF pin is being changed.
  esp_err_t HandlePortalClose(httpd_req_t* req);
}  // namespace OpenShock::CaptivePortal
