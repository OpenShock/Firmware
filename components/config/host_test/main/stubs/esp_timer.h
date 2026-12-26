#pragma once

// Host-test stand-in: the clock only moves when a test moves it (test_gateway_backend.cpp).
#include <stdint.h>

#ifdef __cplusplus
extern "C"
#endif
  int64_t esp_timer_get_time(void);
