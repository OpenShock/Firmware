// Host-only (linux target) test binary for core's network code. FreeRTOS and the network stack are
// simulated (host_fakes.cpp), so there is no ESP startup - drive Unity directly.
#include "host_fakes.h"

#include "unity.h"

#include "BoardDescriptor.h"
#include "GatewayConnectionManager.h"
#include "network/NetworkManager.h"
#include "wifi/WiFiManager.h"

#include <cstdio>

extern "C" int main(void)
{
  OpenShock::Board::Init();

  // Once, in the firmware's order: what these set up lives as long as the process. Tests start with HostFake::Reset().
  if (!OpenShock::NetworkManager::Init() || !OpenShock::GatewayConnectionManager::Init() || !OpenShock::WiFiManager::Init()) {
    std::fputs("Init failed\n", stderr);
    return 1;
  }
  HostFake::StartNetifHandlers();

  UNITY_BEGIN();
  unity_run_all_tests();
  return UNITY_END();
}
