// Host-only (linux target) test binary for the diagnostics component's pure logic.
#include "unity.h"

#include "BoardDescriptor.h"

extern "C" int main(void)
{
  OpenShock::Board::Init();

  UNITY_BEGIN();
  unity_run_all_tests();
  return UNITY_END();
}
