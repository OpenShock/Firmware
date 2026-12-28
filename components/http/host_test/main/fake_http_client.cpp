#include "fake_http_client.h"

#include "OpenShock.h"

#include <esp_http_client.h>
#include <esp_timer.h>

#include "unity.h"

#include <algorithm>

Fake::State Fake::http;

struct esp_http_client {
  std::string url;
  esp_http_client_method_t method;
  esp_err_t (*eventHandler)(esp_http_client_event_t* evt);
  void* userData;
  int timeoutMs;
  bool connected;
  Fake::Exchange exchange;
  std::size_t received;
  std::size_t uploaded;
};

void Fake::Reset(std::vector<Exchange> script)
{
  const int64_t now = http.now + 24 * 60 * 60'000;
  http              = {};
  http.now          = now;
  http.script       = std::move(script);
}

const char* OpenShock::Constants::UserAgent()
{
  return "host";
}

extern "C" int64_t esp_timer_get_time(void)
{
  return Fake::http.now * 1000;
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t* config)
{
  ++Fake::http.handles;
  ++Fake::http.openHandles;
  return new esp_http_client {config->url, config->method, config->event_handler, config->user_data, config->timeout_ms, false, {}, 0, 0};
}
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client)
{
  --Fake::http.openHandles;
  delete client;
  return ESP_OK;
}
esp_err_t esp_http_client_close(esp_http_client_handle_t client)
{
  client->connected = false;
  return ESP_OK;
}
esp_err_t esp_http_client_set_url(esp_http_client_handle_t client, const char* url)
{
  if (Fake::http.rejectUrl) {
    return ESP_ERR_INVALID_ARG;
  }
  client->url = url;
  return ESP_OK;
}
esp_err_t esp_http_client_set_method(esp_http_client_handle_t client, esp_http_client_method_t method)
{
  client->method = method;
  return ESP_OK;
}
esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t client, int timeout_ms)
{
  TEST_ASSERT_GREATER_THAN(0, timeout_ms);
  client->timeoutMs = timeout_ms;
  return ESP_OK;
}
esp_err_t esp_http_client_set_header(esp_http_client_handle_t, const char*, const char*)
{
  return ESP_OK;
}
esp_err_t esp_http_client_delete_header(esp_http_client_handle_t, const char*)
{
  return ESP_OK;
}
esp_err_t esp_http_client_open(esp_http_client_handle_t client, int)
{
  TEST_ASSERT_FALSE_MESSAGE(Fake::http.script.empty(), "a request the test did not expect");
  client->connected = true;
  client->exchange  = Fake::http.script.front();
  client->received  = 0;
  client->uploaded  = 0;
  Fake::http.script.erase(Fake::http.script.begin());
  Fake::http.requested.push_back(client->url);
  Fake::http.posted.push_back(client->method == HTTP_METHOD_POST);
  return ESP_OK;
}
int esp_http_client_write(esp_http_client_handle_t client, const char* buffer, int len)
{
  TEST_ASSERT_TRUE(client->connected);
  const std::size_t n = std::min<std::size_t>(len, client->exchange.uploadLimit - client->uploaded);
  Fake::http.uploaded.append(buffer, n);
  client->uploaded += n;
  if (n == static_cast<std::size_t>(len)) {
    return len;
  }
  // Like the real one, which doesn't say how much of `len` it got rid of before it failed
  if (client->exchange.uploadStalls) {
    Fake::http.now += client->timeoutMs;
    return 0;
  }
  return -1;
}
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client)
{
  ++Fake::http.headerFetches;
  if (client->exchange.closed) {
    return ESP_FAIL;
  }
  if (client->exchange.headerDelayMs >= client->timeoutMs) {
    Fake::http.now += client->timeoutMs;
    return -ESP_ERR_HTTP_EAGAIN;
  }
  Fake::http.now += client->exchange.headerDelayMs;
  if (client->exchange.retryAfter != nullptr) {
    std::string key = "Retry-After", value = client->exchange.retryAfter;
    esp_http_client_event_t event = {HTTP_EVENT_ON_HEADER, client->userData, key.data(), value.data()};
    client->eventHandler(&event);
  }
  return client->exchange.chunked ? 0 : static_cast<int64_t>(client->exchange.length);
}
int esp_http_client_get_status_code(esp_http_client_handle_t client)
{
  return client->exchange.status;
}
bool esp_http_client_is_chunked_response(esp_http_client_handle_t client)
{
  return client->exchange.chunked;
}
int esp_http_client_read(esp_http_client_handle_t client, char* buffer, int len)
{
  const std::size_t end = std::min(client->exchange.length, client->exchange.stallAt);
  const std::size_t n   = std::min<std::size_t>(len, end - client->received);
  if (n == 0) {
    if (client->received == client->exchange.length) {
      return 0;
    }
    Fake::http.now += client->timeoutMs;
    return -ESP_ERR_HTTP_EAGAIN;
  }
  std::fill_n(buffer, n, 'x');
  client->received += n;
  Fake::http.now += static_cast<int64_t>(n) / client->exchange.bytesPerMs;
  return static_cast<int>(n);
}
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t client)
{
  return client->received == client->exchange.length;
}
