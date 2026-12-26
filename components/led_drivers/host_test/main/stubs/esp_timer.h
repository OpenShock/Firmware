#pragma once

#include <esp_err.h>

#include <cstdint>

using esp_timer_handle_t = int*;
enum esp_timer_dispatch_t {
  ESP_TIMER_TASK
};
struct esp_timer_create_args_t {
  void (*callback)(void*);
  void* arg;
  esp_timer_dispatch_t dispatch_method;
  const char* name;
  bool skip_unhandled_events;
};

int64_t esp_timer_get_time();
esp_err_t esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* out);
esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t us);
esp_err_t esp_timer_stop(esp_timer_handle_t timer);
