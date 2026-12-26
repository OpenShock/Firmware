#include "fakes.h"

#include "unity.h"

#include "util/TaskUtils.h"

#include <freertos/queue.h>

// CMock generates C headers without C++ linkage guards.
extern "C" {
#include "Mockesp_timer.h"
#include "Mockqueue.h"
#include "Mocktask.h"
}

namespace CommonFake {
  int64_t Now         = 1'000'000;
  bool FailTaskCreate = false;
  int Notifications   = 0;
  std::function<void()> OnDelay;
  std::function<void()> OnStop;

  static TaskFunction_t s_taskFunction = nullptr;
  static void* s_taskArg               = nullptr;

  void RunTask()
  {
    s_taskFunction(s_taskArg);
  }
}  // namespace CommonFake

using namespace CommonFake;

// Mutexes: a held one can only be released by whoever would block on it, so waiting for it fails the test
struct FakeMutex {
  bool held = false;
};

static FakeMutex* AsMutex(QueueHandle_t handle)
{
  return reinterpret_cast<FakeMutex*>(handle);
}

static QueueHandle_t fakeCreateMutexStatic(const uint8_t, StaticQueue_t*, int)
{
  return reinterpret_cast<QueueHandle_t>(new FakeMutex());
}

static BaseType_t fakeTake(QueueHandle_t handle, TickType_t ticksToWait, int)
{
  if (AsMutex(handle)->held) {
    TEST_ASSERT_TRUE_MESSAGE(ticksToWait != portMAX_DELAY, "taking a held mutex would deadlock");
    return pdFALSE;
  }
  AsMutex(handle)->held = true;
  return pdTRUE;
}

static BaseType_t fakeGive(QueueHandle_t handle, const void* const, TickType_t, const BaseType_t, int)
{
  bool wasHeld          = AsMutex(handle)->held;
  AsMutex(handle)->held = false;
  return wasHeld ? pdTRUE : pdFALSE;
}

static void fakeDelete(QueueHandle_t handle, int)
{
  delete AsMutex(handle);
}

static void fakeDelay(const TickType_t ticks, int)
{
  Now += static_cast<int64_t>(ticks) * portTICK_PERIOD_MS;
  if (OnDelay) {
    OnDelay();
  }
}

static BaseType_t fakeNotify(TaskHandle_t, UBaseType_t, uint32_t, eNotifyAction, uint32_t*, int)
{
  Notifications++;
  return pdPASS;
}

static int64_t fakeGetTime(int)
{
  return Now * 1000;
}

__attribute__((constructor(101))) static void installMockCallbacks()
{
  xQueueCreateMutexStatic_Stub(fakeCreateMutexStatic);
  xQueueSemaphoreTake_Stub(fakeTake);
  xQueueGenericSend_Stub(fakeGive);
  vQueueDelete_Stub(fakeDelete);
  vTaskDelay_Stub(fakeDelay);
  xTaskGenericNotify_Stub(fakeNotify);
  esp_timer_get_time_Stub(fakeGetTime);
}

BaseType_t OpenShock::TaskUtils::TaskCreateUniversal(TaskFunction_t pvTaskCode, const char* const, const uint32_t, void* const pvParameters, UBaseType_t, TaskHandle_t* const pvCreatedTask, const BaseType_t)
{
  if (FailTaskCreate) {
    return pdFAIL;
  }
  s_taskFunction = pvTaskCode;
  s_taskArg      = pvParameters;
  *pvCreatedTask = reinterpret_cast<TaskHandle_t>(&s_taskFunction);
  return pdPASS;
}

void OpenShock::TaskUtils::TaskExiting(TaskExitFlag& exited)
{
  exited.store(true);
}

void OpenShock::TaskUtils::StopTask(TaskHandle_t, TaskExitFlag&, const char*, const char*, TickType_t)
{
  if (OnStop) {
    OnStop();
  }
}
