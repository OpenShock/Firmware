// Host-only (linux target) test binary for the migration component. Runs on ESP-IDF's FreeRTOS POSIX port, which calls
// app_main from its main task. The exit code is the Unity failure count.
#include "unity.h"

#include <cstdlib>

extern "C" void app_main(void)
{
  UNITY_BEGIN();
  unity_run_all_tests();
  std::exit(UNITY_END());
}
