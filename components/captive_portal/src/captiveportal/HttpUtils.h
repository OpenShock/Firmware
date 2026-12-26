#pragma once

#include "captiveportal/HttpParams.h"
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
  inline constexpr const char* S409 = "409 Conflict";
  inline constexpr const char* S429 = "429 Too Many Requests";
  inline constexpr const char* S500 = "500 Internal Server Error";
  inline constexpr const char* S503 = "503 Service Unavailable";

  esp_err_t sendResp(httpd_req_t* req, const char* status, const char* type, std::string_view body);

  /// @brief Whether the request's Origin header, if it has one, is one that may use the portal (IsAllowedOriginValue).
  [[nodiscard]] bool isAllowedOrigin(httpd_req_t* req);

  namespace detail {
    void registerHandler(httpd_handle_t server, const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*), void* userCtx);

    // Answers a request that must not reach the portal's handlers; false if there was nothing against it.
    [[nodiscard]] bool answerForeignRequest(httpd_req_t* req, esp_err_t& result);

    // httpd has no hook that runs before every request, so each route is wrapped in this. A request addressed to
    // another host (a connectivity probe, a page on a hijacked or rebound name) gets the captive redirect, and one that
    // changes something on behalf of another site's page is refused.
    template<esp_err_t (*Handler)(httpd_req_t*)>
    esp_err_t ownRequestsOnly(httpd_req_t* req)
    {
      esp_err_t result = ESP_OK;
      if (answerForeignRequest(req, result)) {
        return result;
      }
      return Handler(req);
    }
  }  // namespace detail

  /// @brief Registers a route that only answers requests addressed to us and, unless it is a GET or HEAD, not sent by
  ///        another site's page (see detail::ownRequestsOnly), logging a failure. With wildcard matching, routes
  ///        registered earlier take priority.
  template<esp_err_t (*Handler)(httpd_req_t*)>
  void registerHandler(httpd_handle_t server, const char* uri, httpd_method_t method, void* userCtx)
  {
    detail::registerHandler(server, uri, method, &detail::ownRequestsOnly<Handler>, userCtx);
  }

  // The request's raw query string, for getParam() / getOptionalParam(). Valid for the whole handler.
  [[nodiscard]] std::string_view getQuery(httpd_req_t* req);
  // Read and URL-decode a query-string parameter. httpd does not decode for us.
  [[nodiscard]] std::expected<std::string, ParamError> getQueryParam(httpd_req_t* req, std::string_view key);
  [[nodiscard]] std::expected<bool, ParamError> getBoolQueryParam(httpd_req_t* req, std::string_view key);

  // Read a urlencoded request body (application/x-www-form-urlencoded).
  [[nodiscard]] std::optional<std::string> recvBody(httpd_req_t* req);
}  // namespace OpenShock::CaptivePortal
