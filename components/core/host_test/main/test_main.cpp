// Host-only (linux target) test binary for core: the LAN API server over real sockets and TLS on the loopback
// interface. Runs on ESP-IDF's FreeRTOS POSIX port, which calls app_main from its main task. The exit code is the
// Unity failure count.
#include "unity.h"

#include <csignal>
#include <cstdlib>

extern "C" void app_main(void)
{
  std::signal(SIGPIPE, SIG_IGN);  // lwIP has no SIGPIPE; a write to a closed connection just fails

  UNITY_BEGIN();
  unity_run_all_tests();
  std::exit(UNITY_END());
}
