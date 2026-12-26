// Host-only (linux target) test binary for the diagnostics component. Runs on ESP-IDF's FreeRTOS POSIX port, which
// starts the scheduler and calls app_main from its main task. The exit code is the Unity failure count.
#include "unity.h"

#include "BoardDescriptor.h"

#include <nvs_flash.h>

#include <signal.h>

#include <cstdlib>

// The POSIX port's tick is a SIGALRM installed without SA_RESTART, so under load a tick fails file calls with EINTR: the
// flash emulation then can't open its partition table.
static void RestartCallsInterruptedByTicks()
{
  struct sigaction tick;
  ESP_ERROR_CHECK(sigaction(SIGALRM, nullptr, &tick) == 0 ? ESP_OK : ESP_FAIL);
  tick.sa_flags |= SA_RESTART;
  ESP_ERROR_CHECK(sigaction(SIGALRM, &tick, nullptr) == 0 ? ESP_OK : ESP_FAIL);
}

// Unity's port fsync()s stdout after every test. With the output in a file on a busy disk that adds up to many seconds,
// which looks like a hang. ESP-IDF makes stdout unbuffered on this target, so there is nothing to flush either.
extern "C" void __wrap_unity_flush(void)
{
}

extern "C" void app_main(void)
{
  RestartCallsInterruptedByTicks();
  OpenShock::Board::Init();  // The test board (test/host_support), as app_main does on the device
  ESP_ERROR_CHECK(nvs_flash_erase());
  ESP_ERROR_CHECK(nvs_flash_init());

  UNITY_BEGIN();
  unity_run_all_tests();
  std::exit(UNITY_END());
}
