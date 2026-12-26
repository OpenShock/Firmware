#pragma once

// Host-test stand-in: the clock is Fake::state.now (fakes.cpp).
#include <stdint.h>

#ifdef __cplusplus
extern "C"
#endif
  int64_t esp_timer_get_time(void);
