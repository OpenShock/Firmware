#pragma once

#include "rfc8908/RFC8908Handler.h"

#include <esp_http_server.h>

#include <expected>
#include <optional>
#include <string>
#include <string_view>

// Small helpers over the esp_http_server request API, for the portal's handlers.
namespace OpenShock::CaptivePortal {
  // HTTP status lines (esp_http_server needs the full "code reason" string, and stores
  // the pointer rather than copying, so these must have static storage duration).
  inline constexpr const char* S200 = "200 OK";
  inline constexpr const char* S304 = "304 Not Modified";
  inline constexpr const char* S400 = "400 Bad Request";
  inline constexpr const char* S403 = "403 Forbidden";
  inline constexpr const char* S406 = "406 Not Acceptable";
  inline constexpr const char* S429 = "429 Too Many Requests";
  inline constexpr const char* S500 = "500 Internal Server Error";
  inline constexpr const char* S503 = "503 Service Unavailable";

  enum class ParamError {
    Missing,
    Invalid,  // present, but not decodable (an encoded NUL) or not a valid value
  };

  esp_err_t sendResp(httpd_req_t* req, const char* status, const char* type, std::string_view body);

  /// @brief Whether the request comes from the portal's own page rather than another website open on the same client.
  ///
  /// Browsers let any page open a WebSocket to, or submit a plain form POST to, any host, so the Origin header is the
  /// only thing telling them apart. Allowed: no Origin (not a browser), the page's own origin (http:// plus the Host it
  /// asked for, which RFC8908::IsForeignHost must already have confined to an IP literal), and a loopback origin (the
  /// frontend dev server, which talks to the hub from localhost). "null" (a sandboxed page) is refused.
  [[nodiscard]] bool isAllowedOrigin(httpd_req_t* req);

  namespace detail {
    esp_err_t rejectOrigin(httpd_req_t* req);

    void registerHandler(httpd_handle_t server, const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*), void* userCtx);

    // httpd has no hook that runs before every request, so each route is wrapped in this. A request addressed to
    // another host (a connectivity probe, a page on a hijacked or rebound name) never reaches a portal handler; it
    // gets the captive redirect instead. One that may change something is also refused when another website sent it.
    template<esp_err_t (*Handler)(httpd_req_t*)>
    esp_err_t ownHostOnly(httpd_req_t* req)
    {
      if (RFC8908::IsForeignHost(req)) {
        return RFC8908::EmitRedirect(req);
      }
      if (req->method != HTTP_GET && req->method != HTTP_HEAD && !isAllowedOrigin(req)) {
        return rejectOrigin(req);
      }
      return Handler(req);
    }
  }  // namespace detail

  /// @brief Registers a route that only answers requests addressed to us and, unless it is a GET or HEAD, sent by our
  ///        own page (see detail::ownHostOnly), logging a failure.
  /// With wildcard matching, routes registered earlier take priority.
  template<esp_err_t (*Handler)(httpd_req_t*)>
  void registerHandler(httpd_handle_t server, const char* uri, httpd_method_t method, void* userCtx)
  {
    detail::registerHandler(server, uri, method, &detail::ownHostOnly<Handler>, userCtx);
  }

  // Read and URL-decode a query-string parameter (key matched case-insensitively, as httpd does). The query is
  // parsed in place in the request URI: no copy, and no limit on the value's length.
  [[nodiscard]] std::expected<std::string, ParamError> getQueryParam(httpd_req_t* req, std::string_view key);
  [[nodiscard]] std::expected<bool, ParamError> getBoolQueryParam(httpd_req_t* req, std::string_view key);

  // The web UI sends booleans as "1"/"0"; "true"/"false" are accepted too.
  [[nodiscard]] std::optional<bool> parseBool(std::string_view str);

  // Read a urlencoded request body (application/x-www-form-urlencoded).
  [[nodiscard]] std::optional<std::string> recvBody(httpd_req_t* req);
  [[nodiscard]] std::expected<std::string, ParamError> getFormParam(std::string_view body, std::string_view key);
}  // namespace OpenShock::CaptivePortal
