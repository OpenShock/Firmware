#include <freertos/FreeRTOS.h>

#include "http/HTTPRequestManager.h"

const char* const TAG = "HTTPRequestManager";

#include "Logging.h"

#include "Convert.h"
#include "OpenShock.h"
#include "RateLimiter.h"
#include "SimpleMutex.h"
#include "StringHelpers.h"
#include "Temporal.h"

#include <esp_crt_bundle.h>
#include <esp_err.h>
#include <esp_http_client.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {
  // Transparent, so a host can be looked up by view: only the first request to a host stores a string.
  struct HostHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view host) const noexcept { return std::hash<std::string_view> {}(host); }
  };
}  // namespace

static OpenShock::SimpleMutex s_rateLimitsMutex                                                                         = {};
static std::unordered_map<std::string, std::shared_ptr<OpenShock::RateLimiter>, HostHash, std::equal_to<>> s_rateLimits = {};

using namespace OpenShock;

// The longest a chunked body, which doesn't say how large it is, may take when the caller asked for a stall timeout.
static constexpr int64_t kUnknownLengthBodyTimeoutMs = 15 * 60 * 1000;

// A server may answer an upload it won't take before it has read all of it (413, 429). When sending the body fails, this is
// how long such an answer is waited for, and what sending leaves of the request's time for that.
static constexpr int64_t kEarlyResponseTimeoutMs = 2000;

const int64_t HTTP_DOWNLOAD_SIZE_LIMIT = CONFIG_OPENSHOCK_HTTP_DOWNLOAD_SIZE_LIMIT_MB * 1024LL * 1024LL;

// "https://api.example.com:443" of "https://api.example.com:443/path?query"
static std::string_view getOriginFromURL(std::string_view url)
{
  auto separator = url.find("://");
  return url.substr(0, url.find_first_of("/?#", separator == std::string_view::npos ? 0 : separator + 3));
}

// Rate limits are kept per host, so the API host gets its own limits independent of CDN/firmware hosts.
static std::string_view getHostFromURL(std::string_view url)
{
  if (url.empty()) {
    return {};
  }

  // Remove the protocol eg. "https://api.example.com:443/path" -> "api.example.com:443/path"
  auto seperator = url.find("://");
  if (seperator != std::string_view::npos) {
    url = url.substr(seperator + 3);
  }

  // Remove the path eg. "api.example.com:443/path" -> "api.example.com:443"
  seperator = url.find('/');
  if (seperator != std::string_view::npos) {
    url = url.substr(0, seperator);
  }

  // Remove the port eg. "api.example.com:443" -> "api.example.com". In a bracketed IPv6 host ("[2001:db8::1]:443")
  // only a colon after the closing bracket starts the port.
  seperator                      = url.rfind(':');
  const std::size_t closeBracket = url.rfind(']');
  if (seperator != std::string_view::npos && (closeBracket == std::string_view::npos || seperator > closeBracket)) {
    url = url.substr(0, seperator);
  }

  return url;
}

static std::shared_ptr<OpenShock::RateLimiter> createRateLimiterForDomain(std::string_view domain)
{
  auto rateLimit = std::make_shared<OpenShock::RateLimiter>();

  // Add default limits
  rateLimit->addLimit(1000, 5);        // 5 per second
  rateLimit->addLimit(10 * 1000, 10);  // 10 per 10 seconds

  // per-domain limits
  if (domain == CONFIG_OPENSHOCK_API_DOMAIN) {
    rateLimit->addLimit(60 * 1000, 12);        // 12 per minute
    rateLimit->addLimit(60 * 60 * 1000, 120);  // 120 per hour
  }

  return rateLimit;
}

static std::shared_ptr<OpenShock::RateLimiter> createRateLimiterForURL(std::string_view url)
{
  std::string_view domain = getHostFromURL(url);
  if (domain.empty()) {
    return nullptr;
  }

  OpenShock::ScopedLock lock__(&s_rateLimitsMutex);

  auto it = s_rateLimits.find(domain);
  if (it == s_rateLimits.end()) {
    it = s_rateLimits.emplace(domain, createRateLimiterForDomain(domain)).first;
  }

  return it->second;
}

HTTP::Client::Client() noexcept
  : m_handle(nullptr)
  , m_origin()
  , m_retryAfterS()
  , m_connectionClose(false)
{
}

HTTP::Client::~Client()
{
  drop();
}

// esp_http_client only exposes response headers through the event stream, so we
// capture the ones we care about here. user_data points at the owning Client.
esp_err_t HTTP::Client::eventHandler(esp_http_client_event_t* evt)
{
  if (evt->event_id != HTTP_EVENT_ON_HEADER) {
    return ESP_OK;
  }

  auto* self = static_cast<Client*>(evt->user_data);
  if (self == nullptr) {
    return ESP_OK;
  }

  if (OpenShock::StringIEquals(evt->header_key, "Retry-After")) {
    self->m_retryAfterS = OpenShock::Convert::ToUint32(evt->header_value);
  } else if (OpenShock::StringIEquals(evt->header_key, "Connection")) {
    self->m_connectionClose = OpenShock::StringIEquals(evt->header_value, "close");
  }

  return ESP_OK;
}

void HTTP::Client::drop()
{
  if (m_handle != nullptr) {
    esp_http_client_close(m_handle);
    esp_http_client_cleanup(m_handle);
    m_handle = nullptr;
  }
  m_origin.clear();
}

HTTP::Response<std::size_t> HTTP::Client::Download(
  const char* url, std::initializer_list<Header> headers, HTTP::GotContentLengthCallback contentLengthCallback, HTTP::DownloadCallback downloadCallback, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs, uint32_t bodyStallTimeoutMs
)
{
  return perform(url, headers, 0, nullptr, contentLengthCallback, downloadCallback, acceptedCodes, timeoutMs, bodyStallTimeoutMs);
}

HTTP::Response<std::size_t> HTTP::Client::Upload(std::string_view url, const std::map<std::string, std::string>& headers, std::size_t contentLength, HTTP::UploadCallback uploadCallback, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs)
{
  auto ignoreLength = [](int) {
    return true;
  };
  auto discard = [](std::size_t, const uint8_t*, std::size_t) {
    return true;
  };

  std::string address(url);
  std::vector<Header> fields;
  fields.reserve(headers.size());
  for (const auto& [name, value] : headers) {
    fields.push_back({name.c_str(), value.c_str()});
  }
  return perform(address.c_str(), fields, contentLength, &uploadCallback, ignoreLength, discard, acceptedCodes, timeoutMs, 0);
}

// ESP_ERR_HTTP_WRITE_DATA (connection broken) and ESP_ERR_HTTP_EAGAIN (peer stopped reading) mean the body was cut short on
// the wire, where the server may still have answered.
esp_err_t HTTP::Client::writeBody(std::size_t length, HTTP::UploadCallback& upload, int64_t deadline, bool& cancelled)
{
  static constexpr std::size_t kChunkSize = 1024;

  std::unique_ptr<uint8_t[]> buffer(new (std::nothrow) uint8_t[kChunkSize]);
  if (buffer == nullptr) {
    OS_LOGE(TAG, "Failed to allocate upload buffer");
    return ESP_ERR_NO_MEM;
  }

  std::size_t offset = 0;
  while (offset < length) {
    const std::size_t capacity = std::min(kChunkSize, length - offset);
    const int produced         = upload(offset, buffer.get(), capacity);
    if (produced <= 0 || static_cast<std::size_t>(produced) > capacity) {
      cancelled = true;
      return ESP_FAIL;
    }

    int sent = 0;
    while (sent < produced) {
      int64_t remaining = deadline - OpenShock::millis();
      if (remaining <= 0) {
        return ESP_ERR_TIMEOUT;
      }
      esp_http_client_set_timeout_ms(m_handle, static_cast<int>(remaining - std::min(kEarlyResponseTimeoutMs, remaining / 2)));

      int written = esp_http_client_write(m_handle, reinterpret_cast<const char*>(buffer.get()) + sent, produced - sent);
      if (written <= 0) {
        return written == 0 ? ESP_ERR_HTTP_EAGAIN : ESP_ERR_HTTP_WRITE_DATA;
      }
      sent += written;
    }

    offset += static_cast<std::size_t>(produced);
  }

  return ESP_OK;
}

HTTP::Response<std::size_t> HTTP::Client::perform(
  const char* url,
  std::span<const Header> headers,
  std::size_t uploadLength,
  HTTP::UploadCallback* upload,
  HTTP::GotContentLengthCallback contentLengthCallback,
  HTTP::DownloadCallback downloadCallback,
  std::span<const uint16_t> acceptedCodes,
  uint32_t timeoutMs,
  uint32_t bodyStallTimeoutMs
)
{
  std::shared_ptr<OpenShock::RateLimiter> rateLimiter = createRateLimiterForURL(url);
  if (rateLimiter == nullptr) {
    return {RequestResult::InvalidURL, 0, 0};
  }

  if (!rateLimiter->tryRequest()) {
    return {RequestResult::RateLimited, 0, 0};
  }

  // Headers are per request: take them off the (possibly reused) handle on every way out of this call.
  struct HeaderCleanup {
    esp_http_client_handle_t& handle;
    std::span<const Header> headers;
    ~HeaderCleanup()
    {
      if (handle == nullptr) {
        return;
      }
      for (const Header& header : headers) {
        esp_http_client_delete_header(handle, header.key);
      }
    }
  } headerCleanup {m_handle, headers};

  int64_t deadline = OpenShock::millis() + timeoutMs;

  // The deadline bounds the whole request. The client applies its timeout per socket operation, so each phase gets
  // what is left of the budget rather than a fresh timeoutMs (DNS resolution can't be bounded from here).
  auto remainingMs = [&]() -> int64_t {
    return deadline - OpenShock::millis();
  };

  // The handle keeps the TLS session of its last connection and offers it on every reconnect, so a server that closed
  // the kept-alive socket costs a resumed handshake instead of a full one. esp_http_client offers it to whatever host
  // the URL names, and it keeps the transport of the scheme it was opened with, so a handle is only reused for the
  // origin it was created for.
  std::string_view origin = getOriginFromURL(url);
  if (m_handle != nullptr && !OpenShock::StringIEquals(m_origin, origin)) {
    drop();
  }

  // Open the connection, reusing the kept-alive handle when possible. If a
  // reused (kept-alive) socket has been closed by the server, close it and
  // reconnect once on the same handle. HTTPS servers are verified against the compiled-in
  // CA bundle via config.crt_bundle_attach below.
  esp_err_t err         = ESP_FAIL;
  int64_t contentLength = -1;
  bool bodyCutShort     = false;  // the server answered an upload it did not get all of
  for (int attempt = 0; attempt < 2; ++attempt) {
    bool reused = m_handle != nullptr;

    // Headers seen on a failed attempt must not carry over to the retry
    m_retryAfterS.reset();
    m_connectionClose = false;

    if (m_handle == nullptr) {
      esp_http_client_config_t config = {};
      config.url                      = url;
      config.user_agent               = OpenShock::Constants::UserAgent();
      config.method                   = upload != nullptr ? HTTP_METHOD_POST : HTTP_METHOD_GET;
      config.timeout_ms               = static_cast<int>(std::max<int64_t>(remainingMs(), 1));
      config.keep_alive_enable        = true;
      config.event_handler            = &Client::eventHandler;
      config.user_data                = this;
      config.crt_bundle_attach        = esp_crt_bundle_attach;  // verify HTTPS servers against the compiled-in CA bundle
      config.save_client_session      = true;                   // resume the TLS session when reconnecting, see above
      // Each transport read is capped at this; the 512-byte default turns a 4 KB body read into eight TLS reads
      config.buffer_size = CONFIG_OPENSHOCK_HTTP_RX_BUFFER_SIZE;

      m_handle = esp_http_client_init(&config);
      if (m_handle == nullptr) {
        OS_LOGE(TAG, "Failed to initialize HTTP client");
        return {RequestResult::RequestFailed, 0, 0};
      }
      m_origin.assign(origin);
    } else {
      // On failure the handle still holds the previous URL (or part of this one), so requesting it would fetch the wrong thing
      if (esp_http_client_set_url(m_handle, url) != ESP_OK) {
        OS_LOGE(TAG, "Invalid URL");
        drop();
        return {RequestResult::InvalidURL, 0, 0};
      }
      esp_http_client_set_method(m_handle, upload != nullptr ? HTTP_METHOD_POST : HTTP_METHOD_GET);
      esp_http_client_set_timeout_ms(m_handle, static_cast<int>(std::max<int64_t>(remainingMs(), 1)));
    }

    for (const Header& header : headers) {
      esp_http_client_set_header(m_handle, header.key, header.value);
    }

    err = esp_http_client_open(m_handle, upload != nullptr ? static_cast<int>(uploadLength) : 0);
    if (err == ESP_OK && upload != nullptr) {
      bool cancelled = false;
      err            = writeBody(uploadLength, *upload, deadline, cancelled);
      if (cancelled) {
        OS_LOGW(TAG, "Request cancelled by upload callback");
        drop();
        return {RequestResult::Cancelled, 0, 0};
      }
      if (err == ESP_ERR_TIMEOUT) {
        OS_LOGW(TAG, "Request timed out");
        drop();
        return {RequestResult::TimedOut, 0, 0};
      }
      if ((err == ESP_ERR_HTTP_WRITE_DATA || err == ESP_ERR_HTTP_EAGAIN) && remainingMs() > 0) {
        esp_http_client_set_timeout_ms(m_handle, static_cast<int>(std::min(remainingMs(), kEarlyResponseTimeoutMs)));
        contentLength = esp_http_client_fetch_headers(m_handle);
        if (contentLength >= 0) {
          bodyCutShort = true;
          err          = ESP_OK;
          break;
        }
        // No answer: err still says why the body could not be sent
      }
    }
    if (err == ESP_OK && remainingMs() <= 0) {
      OS_LOGW(TAG, "Request timed out");
      drop();
      return {RequestResult::TimedOut, 0, 0};
    }
    if (err == ESP_OK) {
      // A server-closed keep-alive socket usually accepts the request write and only fails here.
      // One whose peer is gone without a word just stays silent: give up on it early enough to leave time for a new one.
      int64_t headerTimeout = std::max<int64_t>(remainingMs(), 1);
      if (upload == nullptr && reused && attempt == 0) {
        headerTimeout = std::clamp<int64_t>(headerTimeout / 2, 1, CONFIG_OPENSHOCK_HTTP_REUSED_SOCKET_TIMEOUT_MS);
      }
      esp_http_client_set_timeout_ms(m_handle, static_cast<int>(headerTimeout));
      contentLength = esp_http_client_fetch_headers(m_handle);
      if (contentLength >= 0) {
        break;
      }
      err = contentLength == -ESP_ERR_HTTP_EAGAIN ? ESP_ERR_TIMEOUT : ESP_FAIL;
    }

    // A failed POST may already have reached the server. Never replay it here.
    if (upload != nullptr || !reused || attempt > 0 || remainingMs() <= 0) {
      const bool timedOut = err == ESP_ERR_TIMEOUT || err == ESP_ERR_HTTP_EAGAIN || remainingMs() <= 0;
      drop();
      if (timedOut) {
        OS_LOGW(TAG, "Request timed out");
        return {RequestResult::TimedOut, 0, 0};
      }
      OS_LOGE(TAG, "Failed to send HTTP request: %s", esp_err_to_name(err));
      return {RequestResult::RequestFailed, 0, 0};
    }
    // Closed, not dropped: the next open reconnects on the same handle and resumes its TLS session
    esp_http_client_close(m_handle);
    OS_LOGD(TAG, "Reused connection failed, reconnecting");
  }
  if (err != ESP_OK) {
    return {RequestResult::RequestFailed, 0, 0};
  }

  // Tears down the connection when it can't be safely reused.
  auto fail = [&](HTTP::RequestResult result, int code, std::size_t written) -> HTTP::Response<std::size_t> {
    drop();
    return {result, code, written};
  };

  int responseCode = esp_http_client_get_status_code(m_handle);

  if (remainingMs() <= 0) {
    OS_LOGW(TAG, "Request timed out");
    return fail(RequestResult::TimedOut, responseCode, 0);
  }

  if (responseCode == 429) {  // Too Many Requests
    // https://developer.mozilla.org/en-US/docs/Web/HTTP/Headers/Retry-After
    // Only delay-seconds (whole seconds, RFC 9110) is parsed; a missing header, an HTTP-date or anything else
    // unparseable gets the minimum.
    uint32_t retryAfter = m_retryAfterS.value_or(CONFIG_OPENSHOCK_HTTP_RETRY_AFTER_MIN_S);

    rateLimiter->blockFor(static_cast<int64_t>(std::clamp<uint32_t>(retryAfter, CONFIG_OPENSHOCK_HTTP_RETRY_AFTER_MIN_S, CONFIG_OPENSHOCK_HTTP_RETRY_AFTER_MAX_S)) * 1000);

    return fail(RequestResult::RateLimited, responseCode, 0);  // body not drained
  }

  if (responseCode == 418) {
    OS_LOGW(TAG, "The server refused to brew coffee because it is, permanently, a teapot.");
  }

  if (!std::ranges::contains(acceptedCodes, responseCode)) {
    OS_LOGD(TAG, "Received unexpected response code %d", responseCode);
    return fail(RequestResult::CodeRejected, responseCode, 0);  // body not drained
  }

  if (bodyCutShort) {
    OS_LOGE(TAG, "The server answered %d without having received the whole upload", responseCode);
    return fail(RequestResult::RequestFailed, responseCode, 0);
  }

  bool chunked = esp_http_client_is_chunked_response(m_handle);

  if (contentLength > HTTP_DOWNLOAD_SIZE_LIMIT) {
    OS_LOGE(TAG, "Content-Length too large");
    return fail(RequestResult::RequestFailed, responseCode, 0);
  }

  if (contentLength > 0) {
    if (!contentLengthCallback(static_cast<int>(contentLength))) {
      OS_LOGW(TAG, "Request cancelled by callback");
      return fail(RequestResult::Cancelled, responseCode, 0);
    }
  } else if (!chunked) {
    // No Content-Length and not chunked => empty body. Nothing to drain.
    if (m_connectionClose) {
      esp_http_client_close(m_handle);  // The next request reconnects on this handle, resuming its TLS session
    }
    return {RequestResult::Success, responseCode, 0};
  }

  uint8_t* buffer = static_cast<uint8_t*>(malloc(CONFIG_OPENSHOCK_HTTP_BUFFER_SIZE));
  if (buffer == nullptr) {
    OS_LOGE(TAG, "Failed to allocate HTTP buffer");
    return fail(RequestResult::InternalError, responseCode, 0);
  }

  if (bodyStallTimeoutMs != 0) {
    int64_t bodyMs = contentLength > 0 ? contentLength * 1000 / CONFIG_OPENSHOCK_HTTP_MIN_BODY_RATE : kUnknownLengthBodyTimeoutMs;
    deadline       = OpenShock::millis() + bodyStallTimeoutMs + bodyMs;
  }

  std::size_t totalWritten   = 0;
  HTTP::RequestResult result = HTTP::RequestResult::Success;

  // esp_http_client_read transparently decodes chunked transfer-encoding.
  int read = 0;
  while (true) {
    int64_t remaining = remainingMs();
    if (remaining <= 0) {
      OS_LOGW(TAG, "Request timed out");
      result = HTTP::RequestResult::TimedOut;
      break;
    }
    if (bodyStallTimeoutMs != 0) {
      remaining = std::min<int64_t>(remaining, bodyStallTimeoutMs);
    }
    esp_http_client_set_timeout_ms(m_handle, static_cast<int>(remaining));

    read = esp_http_client_read(m_handle, reinterpret_cast<char*>(buffer), static_cast<int>(CONFIG_OPENSHOCK_HTTP_BUFFER_SIZE));
    if (read == -ESP_ERR_HTTP_EAGAIN) {
      OS_LOGW(TAG, "Request timed out");  // The budget ran out inside the read, or the body stalled
      result = HTTP::RequestResult::TimedOut;
      break;
    }
    if (read <= 0) {
      break;
    }

    // Content-Length was checked against the limit up front, a chunked body is only bounded here
    if (static_cast<int64_t>(totalWritten) + read > HTTP_DOWNLOAD_SIZE_LIMIT) {
      OS_LOGE(TAG, "Response body exceeds %d MB", CONFIG_OPENSHOCK_HTTP_DOWNLOAD_SIZE_LIMIT_MB);
      result = HTTP::RequestResult::RequestFailed;
      break;
    }

    if (!downloadCallback(totalWritten, buffer, static_cast<std::size_t>(read))) {
      OS_LOGW(TAG, "Request cancelled by callback");
      result = HTTP::RequestResult::Cancelled;
      break;
    }

    totalWritten += static_cast<std::size_t>(read);
  }

  free(buffer);

  if (result == HTTP::RequestResult::Success && (read < 0 || !esp_http_client_is_complete_data_received(m_handle))) {
    OS_LOGW(TAG, "Response body was not fully received");
    result = HTTP::RequestResult::RequestFailed;
  }

  if (result != HTTP::RequestResult::Success) {
    return fail(result, responseCode, totalWritten);  // connection state uncertain
  }

  // Success: keep the connection alive for the next request unless the server closed it. Even then the handle stays,
  // so the next request reconnects on it and resumes its TLS session.
  if (m_connectionClose) {
    esp_http_client_close(m_handle);
  }

  return {result, responseCode, totalWritten};
}

HTTP::Response<std::string> HTTP::Client::GetString(const char* url, std::initializer_list<Header> headers, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs)
{
  std::string result;

  auto allocator = [&result](std::size_t contentLength) {
    if (contentLength > CONFIG_OPENSHOCK_HTTP_MAX_STRING_RESPONSE_SIZE) {
      OS_LOGE(TAG, "Response too large (%zu bytes)", contentLength);
      return false;
    }
    result.reserve(contentLength);
    return true;
  };
  auto writer = [&result](std::size_t offset, const uint8_t* data, std::size_t len) {
    if (result.size() + len > CONFIG_OPENSHOCK_HTTP_MAX_STRING_RESPONSE_SIZE) {
      OS_LOGE(TAG, "Response exceeds %d bytes", CONFIG_OPENSHOCK_HTTP_MAX_STRING_RESPONSE_SIZE);
      return false;
    }
    result.append(reinterpret_cast<const char*>(data), len);
    return true;
  };

  auto response = Download(url, headers, allocator, writer, acceptedCodes, timeoutMs);
  if (response.result != RequestResult::Success) {
    return {response.result, response.code, {}};
  }

  return {response.result, response.code, std::move(result)};
}
