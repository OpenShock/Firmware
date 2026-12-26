// Host-only (linux target) test binary for the ota component. Runs on ESP-IDF's FreeRTOS POSIX port, which calls
// app_main from its main task, with the real config store and flash emulation. The exit code is the Unity failure count.
#include "unity.h"

#include "BoardDescriptor.h"

#include <esp_event.h>
#include <esp_log.h>

#include <cstdlib>

extern "C" void app_main(void)
{
  OpenShock::Board::Init();
  ESP_ERROR_CHECK(esp_event_loop_create_default());  // the manager registers its network event handlers on it
  esp_log_level_set("event", ESP_LOG_ERROR);         // ... again on every simulated boot

  UNITY_BEGIN();
  unity_run_all_tests();
  std::exit(UNITY_END());
}
