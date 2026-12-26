#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "faults.h"

#include <esp_partition.h>
#include <nvs.h>
#include <nvs_flash.h>

namespace Faults {
  std::string hiddenPartition;
  Fault nvsInit, nvsOpen, nvsSet, nvsGet, erase, read;
  uint32_t uptimeSeconds = 0;

  void reset()
  {
    hiddenPartition.clear();
    nvsInit = nvsOpen = nvsSet = nvsGet = erase = read = Fault {};
    uptimeSeconds                                      = 0;
  }
}  // namespace Faults

extern "C" {
const esp_partition_t* __real_esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype, const char* label);
const esp_partition_t* __wrap_esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype, const char* label)
{
  if (label != nullptr && !Faults::hiddenPartition.empty() && Faults::hiddenPartition == label) return nullptr;
  return __real_esp_partition_find_first(type, subtype, label);
}

esp_err_t __real_nvs_flash_init_partition(const char* label);
esp_err_t __wrap_nvs_flash_init_partition(const char* label)
{
  return Faults::nvsInit.hit(label) ? Faults::nvsInit.error : __real_nvs_flash_init_partition(label);
}

esp_err_t __real_nvs_open_from_partition(const char* label, const char* ns, nvs_open_mode_t mode, nvs_handle_t* out);
esp_err_t __wrap_nvs_open_from_partition(const char* label, const char* ns, nvs_open_mode_t mode, nvs_handle_t* out)
{
  return Faults::nvsOpen.hit(label) ? Faults::nvsOpen.error : __real_nvs_open_from_partition(label, ns, mode, out);
}

esp_err_t __real_nvs_set_u8(nvs_handle_t handle, const char* key, uint8_t value);
esp_err_t __wrap_nvs_set_u8(nvs_handle_t handle, const char* key, uint8_t value)
{
  return Faults::nvsSet.hit(key) ? Faults::nvsSet.error : __real_nvs_set_u8(handle, key, value);
}

esp_err_t __real_nvs_set_blob(nvs_handle_t handle, const char* key, const void* value, size_t length);
esp_err_t __wrap_nvs_set_blob(nvs_handle_t handle, const char* key, const void* value, size_t length)
{
  return Faults::nvsSet.hit(key) ? Faults::nvsSet.error : __real_nvs_set_blob(handle, key, value, length);
}

esp_err_t __real_nvs_set_str(nvs_handle_t handle, const char* key, const char* value);
esp_err_t __wrap_nvs_set_str(nvs_handle_t handle, const char* key, const char* value)
{
  return Faults::nvsSet.hit(key) ? Faults::nvsSet.error : __real_nvs_set_str(handle, key, value);
}

esp_err_t __real_nvs_get_blob(nvs_handle_t handle, const char* key, void* out, size_t* length);
esp_err_t __wrap_nvs_get_blob(nvs_handle_t handle, const char* key, void* out, size_t* length)
{
  return Faults::nvsGet.hit(key) ? Faults::nvsGet.error : __real_nvs_get_blob(handle, key, out, length);
}

esp_err_t __real_nvs_get_str(nvs_handle_t handle, const char* key, char* out, size_t* length);
esp_err_t __wrap_nvs_get_str(nvs_handle_t handle, const char* key, char* out, size_t* length)
{
  return Faults::nvsGet.hit(key) ? Faults::nvsGet.error : __real_nvs_get_str(handle, key, out, length);
}

esp_err_t __real_esp_partition_erase_range(const esp_partition_t* partition, size_t offset, size_t size);
esp_err_t __wrap_esp_partition_erase_range(const esp_partition_t* partition, size_t offset, size_t size)
{
  return Faults::erase.hit(partition->label) ? Faults::erase.error : __real_esp_partition_erase_range(partition, offset, size);
}

esp_err_t __real_esp_partition_read(const esp_partition_t* partition, size_t offset, void* out, size_t size);
esp_err_t __wrap_esp_partition_read(const esp_partition_t* partition, size_t offset, void* out, size_t size)
{
  return Faults::read.hit(partition->label) ? Faults::read.error : __real_esp_partition_read(partition, offset, out, size);
}

TickType_t __real_xTaskGetTickCount(void);
TickType_t __wrap_xTaskGetTickCount(void)
{
  return __real_xTaskGetTickCount() + Faults::uptimeSeconds * configTICK_RATE_HZ;
}

[[noreturn]] void __wrap_esp_restart(void)
{
  throw Faults::Restarted {};
}
}
