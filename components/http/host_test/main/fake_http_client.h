#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Fake {
  // How the server deals with one request sent to it, in order
  struct Exchange {
    static constexpr int64_t kNever = INT64_MAX;

    int64_t headerDelayMs = 0;      // kNever: silence, as from a socket whose peer is gone
    bool closed           = false;  // the server closed the connection before answering
    int status            = 200;
    std::size_t length    = 0;      // body bytes
    bool chunked          = false;
    int64_t bytesPerMs    = 1000;
    std::size_t stallAt   = SIZE_MAX;    // nothing more comes after this many body bytes

    std::size_t uploadLimit = SIZE_MAX;  // the server takes this many request-body bytes, then resets the connection...
    bool uploadStalls       = false;     // ...or just stops reading
    const char* retryAfter  = nullptr;   // "Retry-After" header
  };

  struct State {
    int64_t now;                         // ms
    std::vector<Exchange> script;
    std::vector<std::string> requested;  // the URL of every request sent
    std::vector<bool> posted;            // whether each of them was a POST
    std::string uploaded;                // request-body bytes the server took, of all requests
    int headerFetches;                   // times a response was waited for
    int handles;                         // created
    int openHandles;
    bool rejectUrl;                      // set_url fails
  };
  extern State http;

  /// @brief A new server. Time goes on, so that the client's rate limits are clear again.
  void Reset(std::vector<Exchange> script);
}  // namespace Fake
