#include "fake_idf.h"

#include "util/TaskUtils.h"

#include <driver/gpio.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/ringbuf.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <deque>
#include <vector>

int64_t FakeIdf::nowMs             = 0;
bool FakeIdf::cardDetect           = false;
void (*FakeIdf::runTask)()         = nullptr;
void (*FakeIdf::shutdownHandler)() = nullptr;

int64_t esp_timer_get_time()
{
  return FakeIdf::nowMs * 1000;
}

int esp_register_shutdown_handler(shutdown_handler_t handler)
{
  FakeIdf::shutdownHandler = handler;
  return 0;
}

int gpio_config(const gpio_config_t*)
{
  return 0;
}

int gpio_get_level(gpio_num_t)
{
#if CONFIG_OPENSHOCK_DIAG_SDCARD_CD_ACTIVE_LOW
  return FakeIdf::cardDetect ? 0 : 1;
#else
  return FakeIdf::cardDetect ? 1 : 0;
#endif
}

// ---------------------------------------------------------------------------------------------------------------------
// Tasks and semaphores

void vTaskDelay(TickType_t ticks)
{
  FakeIdf::nowMs += ticks;
}

uint32_t ulTaskNotifyTakeIndexed(UBaseType_t, BaseType_t, TickType_t timeout)
{
  FakeIdf::nowMs += timeout;
  return 0;
}

void xTaskNotifyGiveIndexed(TaskHandle_t, UBaseType_t)
{
}

BaseType_t OpenShock::TaskUtils::TaskCreateUniversal(TaskFunction_t, const char* const, const uint32_t, void* const, UBaseType_t, TaskHandle_t* const handle, const BaseType_t)
{
  static int s_task;
  *handle = &s_task;  // Never run: the tests call the steps of the task themselves
  return pdPASS;
}

SemaphoreHandle_t xSemaphoreCreateMutex()
{
  return new StaticSemaphore_t {1};
}

SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* storage)
{
  storage->count = 1;
  return storage;
}

SemaphoreHandle_t xSemaphoreCreateBinary()
{
  return new StaticSemaphore_t {0};
}

void vSemaphoreDelete(SemaphoreHandle_t)
{
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t timeout)
{
  const int64_t deadline = FakeIdf::nowMs + timeout;
  while (semaphore->count == 0) {
    if (FakeIdf::nowMs >= deadline) {
      return pdFALSE;
    }
    if (FakeIdf::runTask == nullptr) {
      FakeIdf::nowMs = deadline;
      continue;
    }
    FakeIdf::runTask();
    if (FakeIdf::nowMs > deadline) {
      return pdFALSE;  // A give that came too late stays for the next take
    }
  }
  semaphore->count--;
  return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore)
{
  semaphore->count = 1;
  return pdTRUE;
}

// ---------------------------------------------------------------------------------------------------------------------
// Ring buffer

struct FakeRingbuf {
  std::size_t capacity;
  std::size_t used = 0;
  std::deque<std::vector<uint8_t>> items;
  std::vector<uint8_t> received;
};

static constexpr std::size_t kItemHeader = 8;

RingbufHandle_t xRingbufferCreate(std::size_t size, RingbufferType_t)
{
  auto* ring     = new FakeRingbuf();
  ring->capacity = size;
  return ring;
}

BaseType_t xRingbufferSendAcquire(RingbufHandle_t ring, void** item, std::size_t size, TickType_t)
{
  if (ring->used + size + kItemHeader > ring->capacity) {
    return pdFALSE;
  }
  ring->used += size + kItemHeader;
  ring->items.emplace_back(size);
  *item = ring->items.back().data();
  return pdTRUE;
}

BaseType_t xRingbufferSendComplete(RingbufHandle_t, void*)
{
  return pdTRUE;
}

BaseType_t xRingbufferSend(RingbufHandle_t ring, const void* data, std::size_t size, TickType_t timeout)
{
  void* item = nullptr;
  if (xRingbufferSendAcquire(ring, &item, size, timeout) != pdTRUE) {
    return pdFALSE;
  }
  std::copy_n(static_cast<const uint8_t*>(data), size, static_cast<uint8_t*>(item));
  return pdTRUE;
}

void* xRingbufferReceive(RingbufHandle_t ring, std::size_t* size, TickType_t timeout)
{
  if (ring->items.empty()) {
    FakeIdf::nowMs += timeout;
    return nullptr;
  }
  ring->received = std::move(ring->items.front());
  ring->items.pop_front();
  *size = ring->received.size();
  return ring->received.data();
}

void vRingbufferReturnItem(RingbufHandle_t ring, void*)
{
  ring->used -= ring->received.size() + kItemHeader;
}

void vRingbufferGetInfo(RingbufHandle_t ring, UBaseType_t*, UBaseType_t*, UBaseType_t*, UBaseType_t*, UBaseType_t* itemsWaiting)
{
  *itemsWaiting = static_cast<UBaseType_t>(ring->items.size());
}
