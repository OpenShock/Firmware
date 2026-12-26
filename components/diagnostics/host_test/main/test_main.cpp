// Host-only (linux target) test binary for the diagnostics component. Runs on ESP-IDF's FreeRTOS POSIX port, which
// starts the scheduler and calls app_main from its main task. The exit code is the Unity failure count.
#include "unity.h"

#include "BoardDescriptor.h"

#include <nvs_flash.h>

#include <cstdlib>

extern "C" void app_main(void)
{
  OpenShock::Board::Init();  // The test board (test/host_support), as app_main does on the device
  ESP_ERROR_CHECK(nvs_flash_erase());
  ESP_ERROR_CHECK(nvs_flash_init());

  UNITY_BEGIN();
  unity_run_all_tests();
  std::exit(UNITY_END());
}
