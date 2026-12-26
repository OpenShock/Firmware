#include <freertos/FreeRTOS.h>

#include "captiveportal/HttpUtils.h"

const char* const TAG = "CaptivePortalHttp";

#include "captiveportal/OriginPolicy.h"
#include "Logging.h"
#include "StringHelpers.h"

using namespace OpenShock;
using namespace OpenShock::CaptivePortal;

esp_err_t CaptivePortal::sendResp(httpd_req_t* req, const char* status, const char* type, std::string_view body)
{
  httpd_resp_set_status(req, status);
  if (type != nullptr) {
    httpd_resp_set_type(req, type);
  }
  return httpd_resp_send(req, body.data(), body.size());
}

void CaptivePortal::detail::registerHandler(httpd_handle_t server, const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*), void* userCtx)
{
  httpd_uri_t def = {};
  def.uri         = uri;
  def.method      = method;
  def.handler     = handler;
  def.user_ctx    = userCtx;
  esp_err_t err   = httpd_register_uri_handler(server, &def);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register handler %s: %s", uri, esp_err_to_name(err));
  }
}

bool CaptivePortal::isAllowedOrigin(httpd_req_t* req)
{
  char origin[sizeof("http://255.255.255.255:65535")];
  esp_err_t err = httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin));
  if (err == ESP_ERR_NOT_FOUND) {
    return true;  // Not a browser page
  }
  if (err != ESP_OK) {
    return false;  // Too long to be one we allow
  }

  char host[sizeof("255.255.255.255:65535")];
  if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK) {
    host[0] = '\0';
  }
  return IsAllowedOriginValue(origin, host);
}

bool CaptivePortal::detail::answerForeignRequest(httpd_req_t* req, esp_err_t& result)
{
  if (RFC8908::IsForeignHost(req)) {
    result = RFC8908::EmitRedirect(req);
    return true;
  }
  if (req->method != HTTP_GET && req->method != HTTP_HEAD && !isAllowedOrigin(req)) {
    // The path only: the query can hold an account link code or a network name
    const std::string_view path = StringSplitByFirst(std::string_view(req->uri), '?').first;
    OS_LOGW(TAG, "Refusing a request to %.*s from another origin", static_cast<int>(path.size()), path.data());
    result = sendResp(req, S403, nullptr, {});
    return true;
  }
  return false;
}

std::string_view CaptivePortal::getQuery(httpd_req_t* req)
{
  // req->uri is the request target as received, NUL-terminated
  return StringSplitByFirst(std::string_view(req->uri), '?').second;
}

std::expected<std::string, ParamError> CaptivePortal::getQueryParam(httpd_req_t* req, std::string_view key)
{
  return getParam(getQuery(req), key);
}

std::expected<bool, ParamError> CaptivePortal::getBoolQueryParam(httpd_req_t* req, std::string_view key)
{
  auto str = getQueryParam(req, key);
  if (!str) {
    return std::unexpected(str.error());
  }
  auto value = parseBool(*str);
  if (!value) {
    return std::unexpected(ParamError::Invalid);
  }
  return *value;
}

std::optional<std::string> CaptivePortal::recvBody(httpd_req_t* req)
{
  int total = req->content_len;
  if (total <= 0 || total > 4096) {
    return std::nullopt;
  }

  // A client that announces a body and then stalls must not hold the (single) httpd task forever.
  static constexpr int kMaxRecvTimeouts = 3;

  std::string out;
  out.resize(total);
  int off      = 0;
  int timeouts = 0;
  while (off < total) {
    int r = httpd_req_recv(req, out.data() + off, total - off);
    if (r == HTTPD_SOCK_ERR_TIMEOUT) {
      if (++timeouts >= kMaxRecvTimeouts) {
        return std::nullopt;
      }
      continue;
    }
    if (r <= 0) {
      return std::nullopt;
    }
    off += r;
  }
  return out;
}
