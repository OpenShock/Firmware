#pragma once

// Single-threaded stand-ins for the FreeRTOS and ESP-IDF calls SdStorage.cpp makes, implemented in fake_idf.cpp. One tick
// is one millisecond of the fake clock, and only a call that waits moves it.

#include <sdkconfig.h>

#include <cstddef>
#include <cstdint>

using BaseType_t  = int;
using UBaseType_t = unsigned;
using TickType_t  = uint32_t;

#define pdTRUE                                1
#define pdFALSE                               0
#define pdPASS                                1
#define portMAX_DELAY                         UINT32_MAX
#define tskNO_AFFINITY                        -1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES 2
#define pdMS_TO_TICKS(ms)                     static_cast<TickType_t>(ms)
