#pragma once

// The part of ESP-IDF's esp_http_server API the portal uses, backed by fake_httpd.cpp, which has no task: the tests
// step it themselves.
#include <esp_err.h>

#include <sys/types.h>

#include <cstddef>
#include <cstdint>

using httpd_handle_t = void*;
using httpd_method_t = int;
enum : int {
  HTTP_DELETE = 0,
  HTTP_GET    = 1,
  HTTP_HEAD   = 2,
  HTTP_POST   = 3,
  HTTP_PUT    = 4
};

#define ESP_ERR_HTTPD_RESULT_TRUNC (0xb000 + 5)
#define HTTPD_SOCK_ERR_FAIL        -1
#define HTTPD_SOCK_ERR_INVALID     -2
#define HTTPD_SOCK_ERR_TIMEOUT     -3

enum httpd_err_code_t {
  HTTPD_400_BAD_REQUEST = 400,
  HTTPD_403_FORBIDDEN   = 403
};
enum httpd_ws_type_t {
  HTTPD_WS_TYPE_CONTINUE = 0,
  HTTPD_WS_TYPE_TEXT     = 1,
  HTTPD_WS_TYPE_BINARY   = 2
};
enum httpd_ws_client_info_t {
  HTTPD_WS_CLIENT_INVALID   = 0,
  HTTPD_WS_CLIENT_HTTP      = 1,
  HTTPD_WS_CLIENT_WEBSOCKET = 2
};

struct httpd_req_t {
  httpd_handle_t handle = nullptr;
  int method            = HTTP_GET;
  const char* uri       = "/";
  size_t content_len    = 0;
  void* user_ctx        = nullptr;
  int fd                = -1;
};

struct httpd_ws_frame_t {
  bool final;
  bool fragmented;
  httpd_ws_type_t type;
  uint8_t* payload;
  size_t len;
};

using httpd_send_func_t = int (*)(httpd_handle_t, int, const char*, size_t, int);

struct httpd_uri_t {
  const char* uri;
  httpd_method_t method;
  esp_err_t (*handler)(httpd_req_t*);
  void* user_ctx;
  bool is_websocket;
  bool handle_ws_control_frames;
  const char* supported_subprotocol;
  esp_err_t (*ws_pre_handshake_cb)(httpd_req_t*);
  esp_err_t (*ws_post_handshake_cb)(httpd_req_t*);
};

esp_err_t httpd_register_uri_handler(httpd_handle_t, const httpd_uri_t*);
esp_err_t httpd_queue_work(httpd_handle_t, void (*)(void*), void*);
esp_err_t httpd_sess_trigger_close(httpd_handle_t, int fd);
esp_err_t httpd_sess_update_lru_counter(httpd_handle_t, int fd);
esp_err_t httpd_sess_set_send_override(httpd_handle_t, int fd, httpd_send_func_t);
void httpd_sess_set_ctx(httpd_handle_t, int fd, void* ctx, void (*free)(void*));
int httpd_req_to_sockfd(httpd_req_t*);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t*, const char* field, char* val, size_t size);
int httpd_req_recv(httpd_req_t*, char*, size_t);
esp_err_t httpd_resp_set_status(httpd_req_t*, const char*);
esp_err_t httpd_resp_set_type(httpd_req_t*, const char*);
esp_err_t httpd_resp_send(httpd_req_t*, const char*, ssize_t);
esp_err_t httpd_resp_send_err(httpd_req_t*, httpd_err_code_t, const char*);
httpd_ws_client_info_t httpd_ws_get_fd_info(httpd_handle_t, int fd);
esp_err_t httpd_ws_recv_frame(httpd_req_t*, httpd_ws_frame_t*, size_t max);
esp_err_t httpd_ws_send_frame(httpd_req_t*, httpd_ws_frame_t*);
esp_err_t httpd_ws_send_frame_async(httpd_handle_t, int fd, httpd_ws_frame_t*);
