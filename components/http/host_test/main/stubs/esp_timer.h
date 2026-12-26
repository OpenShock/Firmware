#pragma once

// Host-test stand-in: the clock is moved by the scripted client (fake_http_client.cpp).
#include <stdint.h>

#ifdef __cplusplus
extern "C"
#endif
  int64_t esp_timer_get_time(void);
