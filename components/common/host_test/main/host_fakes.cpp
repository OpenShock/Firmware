#include "host_fakes.h"

#include "unity.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <esp_task_wdt.h>

// CMock generates C headers without C++ linkage guards.
extern "C" {
#include "Mockesp_timer.h"
#include "Mockidf_additions.h"  // xTaskCreatePinnedToCore, which xTaskCreate forwards to
#include "Mockqueue.h"
#include "Mocktask.h"
}

#include <ucontext.h>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <utility>
#include <vector>

namespace {
  struct FakeMutex {
    bool held;
  };

  struct FakeTask {
    TaskFunction_t fn;
    void* arg;
    bool deleted;
    uint32_t notifications;
    ucontext_t context;
    std::vector<char> stack;
  };

  std::vector<std::unique_ptr<FakeTask>> s_tasks;
  FakeTask* s_running = nullptr;
  ucontext_t s_testContext;
  int s_heldMutexes = 0;

  int64_t ticksToMs(TickType_t ticks)
  {
    return static_cast<int64_t>(ticks) * portTICK_PERIOD_MS;
  }

  // Ends the running task's turn.
  void yield()
  {
    swapcontext(&s_running->context, &s_testContext);
  }

  void taskEntry()
  {
    s_running->fn(s_running->arg);
    // FreeRTOS aborts when a task function returns; a task must always end in vTaskDelete().
    std::abort();
  }
}  // namespace

namespace HostFake {
  int64_t Now          = 1'000'000;
  bool FailTaskCreate  = false;
  bool TaskTouchedDead = false;

  void Reset()
  {
    Now             = 1'000'000;
    FailTaskCreate  = false;
    TaskTouchedDead = false;
  }

  void RunTasks()
  {
    for (std::size_t i = 0; i < s_tasks.size(); i++) {
      if (!s_tasks[i]->deleted) {
        s_running = s_tasks[i].get();
        swapcontext(&s_testContext, &s_running->context);
        s_running = nullptr;
      }
    }
  }

  std::size_t LiveTasks()
  {
    return static_cast<std::size_t>(std::ranges::count_if(s_tasks, [](const auto& task) { return !task->deleted; }));
  }

  int HeldMutexes()
  {
    return s_heldMutexes;
  }
}  // namespace HostFake

using namespace HostFake;

// --- Mutexes ---

static QueueHandle_t fakeCreateMutexStatic(const uint8_t, StaticQueue_t*, int)
{
  return reinterpret_cast<QueueHandle_t>(new FakeMutex {.held = false});
}

static BaseType_t fakeSemaphoreTake(QueueHandle_t handle, TickType_t ticksToWait, int)
{
  auto* mutex = reinterpret_cast<FakeMutex*>(handle);
  if (mutex->held) {
    // Nothing here blocks while holding a mutex, so waiting for a held one would never end.
    TEST_ASSERT_TRUE_MESSAGE(ticksToWait != portMAX_DELAY, "waiting forever on a mutex that is already held would deadlock");
    Now += ticksToMs(ticksToWait);
    return pdFALSE;
  }
  mutex->held = true;
  s_heldMutexes++;
  return pdTRUE;
}

static BaseType_t fakeSemaphoreGive(QueueHandle_t handle, const void* const, TickType_t, const BaseType_t, int)
{
  auto* mutex = reinterpret_cast<FakeMutex*>(handle);
  if (!mutex->held) {
    return pdFALSE;
  }
  mutex->held = false;
  s_heldMutexes--;
  return pdTRUE;
}

static void fakeSemaphoreDelete(QueueHandle_t handle, int)
{
  delete reinterpret_cast<FakeMutex*>(handle);
}

// --- Tasks ---

static BaseType_t fakeTaskCreate(TaskFunction_t fn, const char* const, const uint32_t, void* const arg, UBaseType_t, TaskHandle_t* const createdTask, const BaseType_t, int)
{
  if (FailTaskCreate) {
    return errCOULD_NOT_ALLOCATE_REQUIRED_MEMORY;
  }

  s_tasks.push_back(std::make_unique<FakeTask>());
  FakeTask& task     = *s_tasks.back();
  task.fn            = fn;
  task.arg           = arg;
  task.deleted       = false;
  task.notifications = 0;
  task.stack.resize(256 * 1024);

  getcontext(&task.context);
  task.context.uc_stack.ss_sp   = task.stack.data();
  task.context.uc_stack.ss_size = task.stack.size();
  task.context.uc_link          = nullptr;
  makecontext(&task.context, taskEntry, 0);

  *createdTask = reinterpret_cast<TaskHandle_t>(&task);
  return pdPASS;
}

static void fakeTaskDelete(TaskHandle_t handle, int)
{
  if (handle != nullptr || s_running == nullptr) {
    std::abort();  // Only a task may end itself
  }
  s_running->deleted = true;
  yield();  // Never resumed
}

static void fakeTaskDelay(const TickType_t ticks, int)
{
  if (s_running != nullptr) {
    yield();
    return;
  }
  Now += ticksToMs(ticks);
  RunTasks();
}

static BaseType_t fakeTaskNotify(TaskHandle_t handle, UBaseType_t, uint32_t, eNotifyAction, uint32_t*, int)
{
  auto* task = reinterpret_cast<FakeTask*>(handle);
  if (task->deleted) {
    TaskTouchedDead = true;
  }
  task->notifications++;
  return pdPASS;
}

static uint32_t fakeTaskNotifyTake(UBaseType_t, BaseType_t, TickType_t ticksToWait, int)
{
  if (s_running->notifications == 0) {
    do {
      yield();
    } while (s_running->notifications == 0 && ticksToWait == portMAX_DELAY);
  }
  return std::exchange(s_running->notifications, 0);
}

static int64_t fakeTimerGetTime(int)
{
  return Now * 1000;
}

// --- Task watchdog (no mock and no linux port) ---

extern "C" esp_err_t esp_task_wdt_add(TaskHandle_t)
{
  return ESP_OK;
}
extern "C" esp_err_t esp_task_wdt_reset(void)
{
  return ESP_OK;
}
extern "C" esp_err_t esp_task_wdt_delete(TaskHandle_t)
{
  return ESP_OK;
}

__attribute__((constructor(101))) static void installMockCallbacks()
{
  xQueueCreateMutexStatic_Stub(fakeCreateMutexStatic);
  xQueueSemaphoreTake_Stub(fakeSemaphoreTake);
  xQueueGenericSend_Stub(fakeSemaphoreGive);
  vQueueDelete_Stub(fakeSemaphoreDelete);
  xTaskCreatePinnedToCore_Stub(fakeTaskCreate);
  vTaskDelete_Stub(fakeTaskDelete);
  vTaskDelay_Stub(fakeTaskDelay);
  xTaskGenericNotify_Stub(fakeTaskNotify);
  ulTaskGenericNotifyTake_Stub(fakeTaskNotifyTake);
  esp_timer_get_time_Stub(fakeTimerGetTime);
}
