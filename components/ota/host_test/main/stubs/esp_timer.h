#pragma once

// Host-test stand-in for what Temporal.h includes; nothing under test reads the clock.
#include <stdint.h>

#ifdef __cplusplus
extern "C"
#endif
  int64_t esp_timer_get_time(void);
