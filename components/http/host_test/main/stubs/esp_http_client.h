#pragma once

// Host-test stand-in for esp_http_client's header: the part HTTPRequestManager.cpp uses, with the real signatures.
// fake_http_client.cpp plays the server.
#include <esp_err.h>

#include <cstdint>

#define ESP_ERR_HTTP_BASE       0x7000
#define ESP_ERR_HTTP_CONNECT    (ESP_ERR_HTTP_BASE + 2)
#define ESP_ERR_HTTP_WRITE_DATA (ESP_ERR_HTTP_BASE + 3)
#define ESP_ERR_HTTP_EAGAIN     (ESP_ERR_HTTP_BASE + 7)

typedef struct esp_http_client* esp_http_client_handle_t;

typedef enum {
  HTTP_EVENT_ERROR = 0,
  HTTP_EVENT_ON_HEADER,
} esp_http_client_event_id_t;

typedef struct esp_http_client_event {
  esp_http_client_event_id_t event_id;
  void* user_data;
  char* header_key;
  char* header_value;
} esp_http_client_event_t;

typedef enum {
  HTTP_METHOD_GET = 0,
  HTTP_METHOD_POST,
} esp_http_client_method_t;

typedef struct {
  const char* url;
  const char* user_agent;
  esp_http_client_method_t method;
  int timeout_ms;
  esp_err_t (*event_handler)(esp_http_client_event_t* evt);
  int buffer_size;
  void* user_data;
  bool keep_alive_enable;
  bool save_client_session;
  esp_err_t (*crt_bundle_attach)(void* conf);
} esp_http_client_config_t;

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t* config);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client);
esp_err_t esp_http_client_close(esp_http_client_handle_t client);
esp_err_t esp_http_client_set_url(esp_http_client_handle_t client, const char* url);
esp_err_t esp_http_client_set_method(esp_http_client_handle_t client, esp_http_client_method_t method);
esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t client, int timeout_ms);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char* key, const char* value);
esp_err_t esp_http_client_delete_header(esp_http_client_handle_t client, const char* key);
esp_err_t esp_http_client_open(esp_http_client_handle_t client, int write_len);
int esp_http_client_write(esp_http_client_handle_t client, const char* buffer, int len);
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client);
int esp_http_client_get_status_code(esp_http_client_handle_t client);
bool esp_http_client_is_chunked_response(esp_http_client_handle_t client);
int esp_http_client_read(esp_http_client_handle_t client, char* buffer, int len);
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t client);
