#pragma once

// Control surface of the fake esp_http_server. Connect() and Frame() do what httpd does for one request, and RunWork()
// runs one item of its work queue, all on the test's own task.
#include <esp_http_server.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace FakeHttpd {
  struct Session {
    bool webSocket           = false;
    bool stalled             = false;  // Every send times out
    void* ctx                = nullptr;
    void (*freeCtx)(void*)   = nullptr;
    httpd_send_func_t sendFn = nullptr;
    int sendAttempts         = 0;
    std::function<void()> afterSend;
    std::string sent;  // The first payload byte of every frame that went out
  };

  extern std::map<int, Session> Sessions;
  extern std::map<std::string, std::string> Headers;  // Of the next request
  extern std::string Status;                          // Of the last response
  extern std::string Body;                            // Of the last response
  extern std::vector<httpd_uri_t> Routes;
  extern size_t WorkCapacity;
  extern bool ForeignHost;
  extern std::vector<uint8_t> Received;  // Socket ids binary messages were dispatched for
  extern std::vector<uint8_t> Released;  // Socket ids that disconnected

  void Reset();
  httpd_handle_t Handle();
  /// @brief A WebSocket handshake on a new connection. Returns whether the connection stays open.
  bool Connect(int fd, bool stalled = false);
  /// @brief A one-byte binary frame. Returns whether the connection stays open.
  bool Frame(int fd);
  void Close(int fd);
  size_t PendingWork();
  bool RunWork();
  void RunAllWork();
}  // namespace FakeHttpd
