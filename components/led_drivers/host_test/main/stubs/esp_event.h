#pragma once

#include <esp_err.h>
#include <freertos/FreeRTOS.h>

#include <cstddef>
#include <cstdint>

using esp_event_base_t    = const char*;
using esp_event_handler_t = void (*)(void*, esp_event_base_t, int32_t, void*);

#define ESP_EVENT_ANY_ID           -1
#define ESP_EVENT_DECLARE_BASE(id) extern esp_event_base_t const id

esp_err_t esp_event_post(esp_event_base_t base, int32_t id, const void* data, size_t size, TickType_t timeout);
esp_err_t esp_event_handler_register(esp_event_base_t base, int32_t id, esp_event_handler_t handler, void* arg);
