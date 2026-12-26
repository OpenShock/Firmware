#pragma once

#include "util/FunctionRef.h"
#include "json/Json.h"

#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// Forward declarations so this public header doesn't pull in <esp_http_client.h>.
// These match the real typedefs exactly, so including the real header elsewhere
// in the same translation unit is fine.
typedef int esp_err_t;
typedef struct esp_http_client* esp_http_client_handle_t;
typedef struct esp_http_client_event esp_http_client_event_t;

namespace OpenShock::HTTP {
  enum class RequestResult : uint8_t {
    InternalError,  // Internal error
    InvalidURL,     // Invalid URL
    RequestFailed,  // Failed to start request
    TimedOut,       // Request timed out
    RateLimited,    // Rate limited (can be both local and global)
    CodeRejected,   // Request completed, but response code was not OK
    ParseFailed,    // Request completed, but JSON parsing failed
    Cancelled,      // Request was cancelled
    Success,        // Request completed successfully
  };

  template<typename T>
  struct [[nodiscard]] Response {
    RequestResult result;
    int code;
    T data;

    Response(RequestResult r, int c, T d)
      : result(r)
      , code(c)
      , data(std::move(d))
    {
    }

    inline const char* ResultToString() const
    {
      switch (result) {
        case RequestResult::InternalError:
          return "Internal error";
        case RequestResult::InvalidURL:
          return "Requested url was invalid";
        case RequestResult::RequestFailed:
          return "Request failed";
        case RequestResult::TimedOut:
          return "Request timed out";
        case RequestResult::RateLimited:
          return "Client was ratelimited";
        case RequestResult::CodeRejected:
          return "Unexpected response code";
        case RequestResult::ParseFailed:
          return "Parsing the response failed";
        case RequestResult::Cancelled:
          return "Request was cancelled";
        case RequestResult::Success:
          return "Success";
      }

      return "Unknown reason";
    }
  };

  // A request header. esp_http_client copies both strings when the header is set, so they only have to live for the
  // duration of the request call; they must be NUL-terminated (the client takes C strings).
  struct Header {
    const char* key;
    const char* value;
  };

  // Callbacks are only invoked during the request call they are passed to, never stored.
  template<typename T>
  using JsonParser               = Util::FunctionRef<std::optional<T>(int code, JSON::JsonView json)>;
  using GotContentLengthCallback = Util::FunctionRef<bool(int contentLength)>;
  using DownloadCallback         = Util::FunctionRef<bool(std::size_t offset, const uint8_t* data, std::size_t len)>;
  // Fills `buffer` with up to `capacity` request-body bytes starting at `offset`; returns how many it wrote (more than 0),
  // or 0 or less to cancel. Offsets only go up: an upload is never sent twice.
  using UploadCallback = Util::FunctionRef<int(std::size_t offset, uint8_t* buffer, std::size_t capacity)>;

  // A reusable HTTP client. URLs are NUL-terminated C strings: esp_http_client parses them as such, and every caller
  // already owns one, so a view would only force a copy. Sequential requests on the same instance reuse the
  // underlying TCP/TLS connection (HTTP keep-alive) when they target the same
  // host, and transparently reconnect when the host changes or the connection
  // drops. The caller owns the lifetime: construct one where several requests
  // are issued back-to-back (e.g. an OTA update) so they share a connection.
  //
  // Not thread-safe. Use a separate Client per task.
  class Client {
  public:
    Client() noexcept;
    ~Client();

    Client(const Client&)            = delete;
    Client& operator=(const Client&) = delete;
    Client(Client&&)                 = delete;
    Client& operator=(Client&&)      = delete;

    /// @param timeoutMs Bounds the whole request.
    /// @param bodyStallTimeoutMs For large bodies: when nonzero, timeoutMs only has to cover the request up to its
    ///        headers. The body may then take as long as it keeps coming: it times out when no data arrives for this
    ///        long, or when it takes longer in total than CONFIG_OPENSHOCK_HTTP_MIN_BODY_RATE allows for its size.
    Response<std::size_t> Download(
      const char* url, std::initializer_list<Header> headers, GotContentLengthCallback contentLengthCallback, DownloadCallback downloadCallback, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs = 10'000, uint32_t bodyStallTimeoutMs = 0
    );
    Response<std::string> GetString(const char* url, std::initializer_list<Header> headers, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs = 10'000);

    /// @brief POSTs a `contentLength`-byte body produced by `uploadCallback`. The response body is read and discarded;
    ///        the returned size is its length. Never retried here, as the server may have acted on a request that failed.
    ///        A server that answers before it has the whole body (413, 429) gets its answer reported like any other,
    ///        except that an accepted code is then RequestFailed.
    Response<std::size_t> Upload(std::string_view url, const std::map<std::string, std::string>& headers, std::size_t contentLength, UploadCallback uploadCallback, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs = 30'000);

    template<typename T>
    Response<T> GetJSON(const char* url, std::initializer_list<Header> headers, JsonParser<T> jsonParser, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs = 10'000)
    {
      auto response = GetString(url, headers, acceptedCodes, timeoutMs);
      if (response.result != RequestResult::Success) {
        return {response.result, response.code, {}};
      }

      // The parsed views point into response.data, which outlives this call; the
      // parser copies out everything it needs before we return.
      JSON::JsonDocument doc;
      if (!doc.parse(response.data)) {
        return {RequestResult::ParseFailed, response.code, {}};
      }

      auto data = jsonParser(response.code, doc.root());
      if (!data) {
        return {RequestResult::ParseFailed, response.code, {}};
      }

      return {response.result, response.code, std::move(*data)};
    }

  private:
    // GET when `upload` is null, otherwise POST with its `uploadLength`-byte body.
    Response<std::size_t> perform(
      const char* url,
      std::span<const Header> headers,
      std::size_t uploadLength,
      UploadCallback* upload,
      GotContentLengthCallback contentLengthCallback,
      DownloadCallback downloadCallback,
      std::span<const uint16_t> acceptedCodes,
      uint32_t timeoutMs,
      uint32_t bodyStallTimeoutMs
    );
    esp_err_t writeBody(std::size_t length, UploadCallback& upload, int64_t deadline, bool& cancelled);
    static esp_err_t eventHandler(esp_http_client_event_t* evt);
    void drop();

    esp_http_client_handle_t m_handle;
    std::string m_origin;                   // scheme://host:port m_handle was created for; its transport and TLS session belong to it
    std::optional<uint32_t> m_retryAfterS;  // "Retry-After" delay-seconds, captured by eventHandler
    bool m_connectionClose;                 // server sent "Connection: close"
  };

  // One-shot helpers: perform a single request on a temporary client. Use a
  // Client directly when issuing several requests to the same host.
  inline Response<std::size_t> Download(const char* url, std::initializer_list<Header> headers, GotContentLengthCallback contentLengthCallback, DownloadCallback downloadCallback, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs = 10'000)
  {
    Client client;
    return client.Download(url, headers, contentLengthCallback, downloadCallback, acceptedCodes, timeoutMs);
  }

  inline Response<std::string> GetString(const char* url, std::initializer_list<Header> headers, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs = 10'000)
  {
    Client client;
    return client.GetString(url, headers, acceptedCodes, timeoutMs);
  }

  template<typename T>
  Response<T> GetJSON(const char* url, std::initializer_list<Header> headers, JsonParser<T> jsonParser, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs = 10'000)
  {
    Client client;
    return client.GetJSON<T>(url, headers, jsonParser, acceptedCodes, timeoutMs);
  }
}  // namespace OpenShock::HTTP
