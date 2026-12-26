#include <freertos/FreeRTOS.h>

#include "fakes.h"

#include "http/HTTPRequestManager.h"
#include "LogTap.h"
#include "OpenShock.h"
#include "util/TaskUtils.h"

#include <esp_core_dump.h>
#include <esp_flash.h>
#include <esp_system.h>

#include <algorithm>
#include <cstring>

using namespace OpenShock;

Fakes::State Fakes::g;

const char* const Constants::FW_VERSION = "2.0.0-test";

static Logging::LogTap s_tap = nullptr;

void Logging::SetTap(LogTap tap)
{
  s_tap = tap;
}

void Fakes::Log(char level, const char* message)
{
  s_tap(level, "Test", message, std::strlen(message));
}

// ---- Coredump partition

static constexpr uint32_t kDumpAddress = 0x1000;

esp_err_t esp_core_dump_image_get(std::size_t* address, std::size_t* size)
{
  if (Fakes::g.dumpGetError != ESP_OK) {
    return Fakes::g.dumpGetError;
  }
  if (Fakes::g.dump.empty()) {
    return ESP_ERR_NOT_FOUND;
  }
  *address = kDumpAddress;
  *size    = Fakes::g.dump.size();
  return ESP_OK;
}
esp_err_t esp_core_dump_image_check()
{
  return Fakes::g.dumpCheckError;
}
esp_err_t esp_core_dump_image_erase()
{
  Fakes::g.dumpErases++;
  Fakes::g.dump.clear();
  return ESP_OK;
}
esp_err_t esp_core_dump_get_panic_reason(char*, std::size_t)
{
  return ESP_ERR_NOT_FOUND;
}
esp_err_t esp_core_dump_get_summary(esp_core_dump_summary_t*)
{
  return ESP_FAIL;
}
esp_err_t esp_flash_read(esp_flash_t*, void* buffer, uint32_t address, uint32_t length)
{
  std::size_t offset = address - kDumpAddress;
  if (offset + length > Fakes::g.dump.size()) {
    return ESP_FAIL;
  }
  std::memcpy(buffer, Fakes::g.dump.data() + offset, length);
  return ESP_OK;
}

// ---- HTTP

HTTP::Response<std::size_t> HTTP::Client::Upload(std::string_view url, const std::map<std::string, std::string>& headers, std::size_t contentLength, UploadCallback uploadCallback, std::span<const uint16_t>, uint32_t)
{
  Fakes::Request request {.url = std::string(url), .headers = headers, .body = {}, .completed = false};
  uint8_t chunk[64];
  while (!Fakes::g.httpFails && request.body.size() < contentLength) {
    if (Fakes::g.beforeChunk) {
      Fakes::g.beforeChunk(request.body.size());
    }
    int produced = uploadCallback(request.body.size(), chunk, std::min(sizeof(chunk), contentLength - request.body.size()));
    if (produced <= 0) {
      break;
    }
    request.body.append(reinterpret_cast<const char*>(chunk), static_cast<std::size_t>(produced));
  }
  request.completed = !Fakes::g.httpFails && request.body.size() == contentLength;
  bool completed    = request.completed;
  Fakes::g.requests.push_back(std::move(request));
  return {completed ? RequestResult::Success : RequestResult::RequestFailed, static_cast<uint16_t>(completed ? 200 : 0), 0};
}

// ---- Upload task

// On the POSIX port the idle task cleans up after a task that deleted itself, with pthread_join() and free(). A tick can
// preempt it while it holds glibc's heap lock. The next task to allocate then waits for that lock without blocking as far
// as FreeRTOS knows, so the idle task, at a lower priority, never runs again to release it: the suite hangs. Park such a
// task instead, so the idle task never touches the heap. The few dozen tasks of a run go away with the process.
extern "C" void __real_vTaskDelete(TaskHandle_t task);
extern "C" void __wrap_vTaskDelete(TaskHandle_t task)
{
  if (task != nullptr && task != xTaskGetCurrentTaskHandle()) {
    __real_vTaskDelete(task);  // Cleaned up by the caller
    return;
  }
  while (true) {
    vTaskSuspend(nullptr);
  }
}

BaseType_t TaskUtils::TaskCreateExpensive(TaskFunction_t code, const char* const name, const uint32_t, void* const parameters, UBaseType_t priority, TaskHandle_t* const createdTask)
{
  Fakes::g.taskCreates++;
  if (Fakes::g.taskCreateFails) {
    return errCOULD_NOT_ALLOCATE_REQUIRED_MEMORY;
  }
  return xTaskCreate(code, name, 65536, parameters, priority, createdTask);
}
