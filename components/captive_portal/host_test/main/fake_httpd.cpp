#include "fake_httpd.h"

#include "rfc8908/RFC8908Handler.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <functional>

namespace FakeHttpd {
  std::map<int, Session> Sessions;
  std::map<std::string, std::string> Headers;
  std::string Status;
  std::string Body;
  std::vector<httpd_uri_t> Routes;
  size_t WorkCapacity = 8;
  bool ForeignHost    = false;
  std::vector<uint8_t> Received;
  std::vector<uint8_t> Released;

  static std::deque<std::function<void()>> s_work;
  static int s_server;

  static bool queue(std::function<void()> work)
  {
    if (s_work.size() >= WorkCapacity) {
      return false;
    }
    s_work.push_back(std::move(work));
    return true;
  }

  static const httpd_uri_t& webSocketRoute()
  {
    return *std::ranges::find_if(Routes, [](const httpd_uri_t& route) { return route.is_websocket; });
  }

  void Reset()
  {
    Sessions.clear();
    Routes.clear();
    Status.clear();
    Body.clear();
    Received.clear();
    Released.clear();
    s_work.clear();
    Headers.clear();
    Headers["Host"]                   = "4.3.2.1";
    Headers["Sec-WebSocket-Protocol"] = "flatbuffers.v2";
    WorkCapacity                      = 8;
    ForeignHost                       = false;
  }

  httpd_handle_t Handle()
  {
    return &s_server;
  }

  static httpd_req_t webSocketRequest(int fd)
  {
    httpd_req_t req;
    req.handle   = Handle();
    req.uri      = "/ws";
    req.user_ctx = webSocketRoute().user_ctx;
    req.fd       = fd;
    return req;
  }

  bool Connect(int fd, bool stalled)
  {
    Sessions[fd]         = Session {};
    Sessions[fd].stalled = stalled;
    httpd_req_t req      = webSocketRequest(fd);
    if (webSocketRoute().ws_pre_handshake_cb(&req) != ESP_OK) {
      Close(fd);
      return false;
    }
    Status                 = "101";
    Sessions[fd].webSocket = true;
    if (webSocketRoute().ws_post_handshake_cb(&req) != ESP_OK) {
      Close(fd);
      return false;
    }
    return true;
  }

  bool Frame(int fd)
  {
    httpd_req_t req = webSocketRequest(fd);
    if (webSocketRoute().handler(&req) != ESP_OK) {
      Close(fd);
      return false;
    }
    return true;
  }

  void Close(int fd)
  {
    auto it = Sessions.find(fd);
    if (it == Sessions.end()) {
      return;
    }
    Session session = it->second;
    Sessions.erase(it);
    if (session.ctx != nullptr) {
      session.freeCtx(session.ctx);
    }
  }

  size_t PendingWork()
  {
    return s_work.size();
  }

  bool RunWork()
  {
    if (s_work.empty()) {
      return false;
    }
    auto work = std::move(s_work.front());
    s_work.pop_front();
    work();
    return true;
  }

  void RunAllWork()
  {
    while (RunWork()) {
    }
  }
}  // namespace FakeHttpd

using namespace FakeHttpd;

esp_err_t httpd_register_uri_handler(httpd_handle_t, const httpd_uri_t* route)
{
  Routes.push_back(*route);
  return ESP_OK;
}
esp_err_t httpd_queue_work(httpd_handle_t, void (*fn)(void*), void* arg)
{
  return queue([fn, arg] { fn(arg); }) ? ESP_OK : ESP_FAIL;
}
esp_err_t httpd_sess_trigger_close(httpd_handle_t, int fd)
{
  return queue([fd] { Close(fd); }) ? ESP_OK : ESP_FAIL;
}
esp_err_t httpd_sess_update_lru_counter(httpd_handle_t, int)
{
  return ESP_OK;
}
esp_err_t httpd_sess_set_send_override(httpd_handle_t, int fd, httpd_send_func_t fn)
{
  Sessions[fd].sendFn = fn;
  return ESP_OK;
}
void httpd_sess_set_ctx(httpd_handle_t, int fd, void* ctx, void (*free)(void*))
{
  Sessions[fd].ctx     = ctx;
  Sessions[fd].freeCtx = free;
}
int httpd_req_to_sockfd(httpd_req_t* req)
{
  return req->fd;
}
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t*, const char* field, char* val, size_t size)
{
  auto it = Headers.find(field);
  if (it == Headers.end()) {
    return ESP_ERR_NOT_FOUND;
  }
  size_t length = std::min(it->second.size(), size - 1);
  memcpy(val, it->second.data(), length);
  val[length] = '\0';
  return length < it->second.size() ? ESP_ERR_HTTPD_RESULT_TRUNC : ESP_OK;
}
int httpd_req_recv(httpd_req_t*, char*, size_t)
{
  return HTTPD_SOCK_ERR_FAIL;
}
esp_err_t httpd_resp_set_status(httpd_req_t*, const char* status)
{
  Status = status;
  return ESP_OK;
}
esp_err_t httpd_resp_set_type(httpd_req_t*, const char*)
{
  return ESP_OK;
}
esp_err_t httpd_resp_send(httpd_req_t*, const char* body, ssize_t length)
{
  Body = body != nullptr && length > 0 ? std::string(body, static_cast<size_t>(length)) : std::string();
  return ESP_OK;
}
esp_err_t httpd_resp_send_err(httpd_req_t*, httpd_err_code_t code, const char*)
{
  Status = std::to_string(static_cast<int>(code));
  return ESP_OK;
}
httpd_ws_client_info_t httpd_ws_get_fd_info(httpd_handle_t, int fd)
{
  auto it = Sessions.find(fd);
  if (it == Sessions.end()) {
    return HTTPD_WS_CLIENT_INVALID;
  }
  return it->second.webSocket ? HTTPD_WS_CLIENT_WEBSOCKET : HTTPD_WS_CLIENT_HTTP;
}
esp_err_t httpd_ws_recv_frame(httpd_req_t*, httpd_ws_frame_t* frame, size_t max)
{
  frame->type  = HTTPD_WS_TYPE_BINARY;
  frame->final = true;
  frame->len   = 1;
  if (max > 0) {
    frame->payload[0] = 'x';
  }
  return ESP_OK;
}
esp_err_t httpd_ws_send_frame(httpd_req_t* req, httpd_ws_frame_t* frame)
{
  return httpd_ws_send_frame_async(req->handle, req->fd, frame);
}
esp_err_t httpd_ws_send_frame_async(httpd_handle_t, int fd, httpd_ws_frame_t* frame)
{
  auto it = Sessions.find(fd);
  if (it == Sessions.end()) {
    return ESP_ERR_INVALID_ARG;
  }
  ++it->second.sendAttempts;
  if (it->second.stalled) {
    return ESP_FAIL;
  }
  it->second.sent += static_cast<char>(frame->payload[0]);
  if (it->second.afterSend) {
    it->second.afterSend();
  }
  return ESP_OK;
}

bool OpenShock::RFC8908::IsForeignHost(httpd_req_t*)
{
  return ForeignHost;
}
esp_err_t OpenShock::RFC8908::EmitRedirect(httpd_req_t*)
{
  Status = "302 Found";
  return ESP_OK;
}
esp_err_t OpenShock::RFC8908::HandleMiss(httpd_req_t*)
{
  Status = "404 Not Found";
  return ESP_OK;
}
