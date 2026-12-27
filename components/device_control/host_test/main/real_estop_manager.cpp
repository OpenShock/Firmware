#include "real_estop_manager.h"

#include "../../src/EStopManager.cpp"

void OpenShock::RealEStopManager::SimulateRestart()
{
  s_estopTask.stop();
  estopmgr_releasePin(s_estopPin);
  s_estopPin            = GPIO_NUM_NC;
  s_estopActivatedAt    = 0;
  s_estopActive         = false;
  s_externallyTriggered = false;
  s_estopInitialized    = false;
  s_storedLatch         = StoredLatch::Unknown;
  s_publishedState      = EStopState::Idle;
}
