// Host-only (linux target) test binary for the 1.x -> 2.x config migration under power cuts, failed writes and flash
// damage. The exit code is the Unity failure count.
#include "unity.h"

#include "BoardDescriptor.h"

#include <cstdlib>

extern "C" void app_main(void)
{
  OpenShock::Board::Init();

  UNITY_BEGIN();
  unity_run_all_tests();
  std::exit(UNITY_END());
}
