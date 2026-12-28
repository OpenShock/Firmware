// Host-only (linux target) test binary. ESP-IDF's FreeRTOS POSIX port starts the scheduler and calls app_main from its
// main task. The exit code is the Unity failure count.
#include "unity.h"

#include <cstdlib>

extern "C" void app_main(void)
{
  UNITY_BEGIN();
  unity_run_all_tests();
  std::exit(UNITY_END());
}
