#pragma once

#include <esp_http_server.h>

namespace OpenShock::RFC8908 {
  bool IsForeignHost(httpd_req_t* req);
  esp_err_t EmitRedirect(httpd_req_t* req);
  esp_err_t HandleMiss(httpd_req_t* req);
}  // namespace OpenShock::RFC8908
