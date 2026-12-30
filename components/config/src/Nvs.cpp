#include "config/Nvs.h"

const char* const TAG = "Config::Nvs";

#include "Logging.h"

#include <nvs_flash.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace OpenShock::Config;

static constexpr int kReopenAttempts = 2;

namespace {
  // The partitions the config uses, and whether a write to one failed since it was last opened. NVS itself does not
  // always notice: when it fails to mark a string or blob as erased, only its copy of the page in RAM says it is.
  struct PartitionState {
    const char* label;
    std::atomic<bool> writeFailed;
  };
  PartitionState s_partitions[] = {
    {"cfg", false},
    {"nvs", false},
  };

  void setWriteFailed(const char* label, bool failed)
  {
    for (PartitionState& partition : s_partitions) {
      if (std::strcmp(partition.label, label) == 0) {
        partition.writeFailed = failed;
      }
    }
  }

  bool hasWriteFailed(const char* label)
  {
    return std::ranges::any_of(s_partitions, [&](const PartitionState& partition) { return partition.writeFailed && std::strcmp(partition.label, label) == 0; });
  }
}  // namespace

bool Nvs::IsReadable(const char* label)
{
  nvs_stats_t stats;
  return !hasWriteFailed(label) && nvs_get_stats(label, &stats) == ESP_OK;
}

bool Nvs::EnsureReadable(const char* label)
{
  nvs_stats_t stats;
  if (!hasWriteFailed(label) && nvs_get_stats(label, &stats) == ESP_ERR_NVS_NOT_INITIALIZED) {
    return false;
  }
  for (int attempt = 0; !IsReadable(label); ++attempt) {
    if (attempt == kReopenAttempts) {
      OS_LOGE(TAG, "NVS partition %s still has a page that cannot be used", label);
      return false;
    }
    OS_LOGW(TAG, "A write to NVS partition %s failed; opening it again", label);
    setWriteFailed(label, true);  // Until it is open again, so that the next call tries too
    (void)nvs_flash_deinit_partition(label);
    esp_err_t err = nvs_flash_init_partition(label);
    if (err != ESP_OK) {
      OS_LOGE(TAG, "Failed to open NVS partition %s again: %s", label, esp_err_to_name(err));
      return false;
    }
    setWriteFailed(label, false);
  }
  return true;
}

bool Nvs::InitPartition(const char* label, bool allowReformat)
{
  esp_err_t err = nvs_flash_init_partition(label);
  if (allowReformat && (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND)) {
    OS_LOGW(TAG, "NVS partition %s unusable (%s), erasing and reformatting", label, esp_err_to_name(err));
    if (nvs_flash_erase_partition(label) != ESP_OK) {
      OS_LOGE(TAG, "Failed to erase NVS partition %s", label);
      return false;
    }
    err = nvs_flash_init_partition(label);
  }
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to initialize NVS partition %s: %s", label, esp_err_to_name(err));
    return false;
  }
  // Opening writes too, to finish what a power cut left undone, and reports success when that fails
  return EnsureReadable(label) || (allowReformat && nvs_flash_init_partition(label) == ESP_OK);
}

bool Nvs::FormatPartition(const char* label)
{
  esp_err_t err = nvs_flash_erase_partition(label);  // closes the partition first when it is up
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to erase NVS partition %s: %s", label, esp_err_to_name(err));
    return false;
  }
  return InitPartition(label, false);
}

std::optional<Nvs::Handle> Nvs::Handle::OpenForWrite(const char* partition, const char* ns)
{
  nvs_handle_t handle = 0;
  esp_err_t err       = nvs_open_from_partition(partition, ns, NVS_READWRITE, &handle);
  if (err == ESP_OK) {
    return Handle(handle, partition);
  }
  if (err != ESP_ERR_NVS_NOT_INITIALIZED && err != ESP_ERR_NVS_PART_NOT_FOUND) {
    setWriteFailed(partition, true);  // Creating the namespace is a write
  }
  OS_LOGE(TAG, "Failed to open %s/%s: %s", partition, ns, esp_err_to_name(err));
  return std::nullopt;
}

std::optional<Nvs::Handle> Nvs::Handle::OpenForLoad(const char* partition, const char* ns)
{
  nvs_handle_t handle = 0;
  esp_err_t err       = nvs_open_from_partition(partition, ns, NVS_READONLY, &handle);
  if (err == ESP_OK) {
    return Handle(handle, partition);
  }
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    return Handle(0, partition);  // The namespace was never written: every key is a default
  }
  OS_LOGE(TAG, "Failed to open %s/%s: %s", partition, ns, esp_err_to_name(err));
  return std::nullopt;
}

Nvs::Handle::Handle(Handle&& other) noexcept
  : m_handle(std::exchange(other.m_handle, 0))
  , m_partition(other.m_partition)
  , m_outOfSpace(other.m_outOfSpace)
{
}

Nvs::Handle& Nvs::Handle::operator=(Handle&& other) noexcept
{
  if (this != &other) {
    if (m_handle != 0) {
      nvs_close(m_handle);
    }
    m_handle     = std::exchange(other.m_handle, 0);
    m_partition  = other.m_partition;
    m_outOfSpace = other.m_outOfSpace;
  }
  return *this;
}

Nvs::Handle::~Handle()
{
  if (m_handle != 0) {
    nvs_close(m_handle);
  }
}

namespace {
  Nvs::Result toResult(esp_err_t err, const char* key)
  {
    if (err == ESP_OK) {
      return Nvs::Result::Found;
    }
    if (err == ESP_ERR_NVS_NOT_FOUND) {
      return Nvs::Result::Missing;
    }
    OS_LOGE(TAG, "Failed to read %s: %s", key, esp_err_to_name(err));
    return Nvs::Result::Error;
  }
}  // namespace

bool Nvs::Handle::checkWrite(esp_err_t err, const char* key)
{
  m_outOfSpace = err == ESP_ERR_NVS_NOT_ENOUGH_SPACE;
  if (err != ESP_OK) {
    setWriteFailed(m_partition, true);
    OS_LOGE(TAG, "Failed to write %s: %s", key, esp_err_to_name(err));
    return false;
  }
  return true;
}

Nvs::Result Nvs::Handle::GetU8(const char* key, uint8_t& out) const
{
  if (!Exists()) return Result::Missing;
  return toResult(nvs_get_u8(m_handle, key, &out), key);
}
Nvs::Result Nvs::Handle::GetI8(const char* key, int8_t& out) const
{
  if (!Exists()) return Result::Missing;
  return toResult(nvs_get_i8(m_handle, key, &out), key);
}
Nvs::Result Nvs::Handle::GetU16(const char* key, uint16_t& out) const
{
  if (!Exists()) return Result::Missing;
  return toResult(nvs_get_u16(m_handle, key, &out), key);
}
Nvs::Result Nvs::Handle::GetI32(const char* key, int32_t& out) const
{
  if (!Exists()) return Result::Missing;
  return toResult(nvs_get_i32(m_handle, key, &out), key);
}

Nvs::Result Nvs::Handle::GetStr(const char* key, std::string& out) const
{
  if (!Exists()) return Result::Missing;
  size_t length = 0;
  Result result = toResult(nvs_get_str(m_handle, key, nullptr, &length), key);
  if (result != Result::Found) {
    return result;
  }
  std::string value(length, '\0');  // length includes the NUL
  result = toResult(nvs_get_str(m_handle, key, value.data(), &length), key);
  if (result != Result::Found) {
    return result;
  }
  value.resize(length > 0 ? length - 1 : 0);
  out = std::move(value);
  return Result::Found;
}

Nvs::Result Nvs::Handle::GetBlob(const char* key, std::vector<uint8_t>& out) const
{
  if (!Exists()) return Result::Missing;
  size_t length = 0;
  Result result = toResult(nvs_get_blob(m_handle, key, nullptr, &length), key);
  if (result != Result::Found) {
    return result;
  }
  std::vector<uint8_t> value(length);
  if (length > 0) {
    result = toResult(nvs_get_blob(m_handle, key, value.data(), &length), key);
    if (result != Result::Found) {
      return result;
    }
  }
  out = std::move(value);
  return Result::Found;
}

bool Nvs::Handle::SetU8(const char* key, uint8_t value)
{
  return checkWrite(nvs_set_u8(m_handle, key, value), key);
}
bool Nvs::Handle::SetBool(const char* key, bool value)
{
  return checkWrite(nvs_set_u8(m_handle, key, value ? 1 : 0), key);
}
bool Nvs::Handle::SetI8(const char* key, int8_t value)
{
  return checkWrite(nvs_set_i8(m_handle, key, value), key);
}
bool Nvs::Handle::SetU16(const char* key, uint16_t value)
{
  return checkWrite(nvs_set_u16(m_handle, key, value), key);
}
bool Nvs::Handle::SetI32(const char* key, int32_t value)
{
  return checkWrite(nvs_set_i32(m_handle, key, value), key);
}
bool Nvs::Handle::SetStr(const char* key, const char* value)
{
  return checkWrite(nvs_set_str(m_handle, key, value), key);
}
bool Nvs::Handle::SetStr(const char* key, const std::string& value)
{
  // nvs_set_str stops at the first NUL: a value with one inside would be stored cut short, so refuse it
  if (value.find('\0') != std::string::npos) {
    OS_LOGE(TAG, "Refusing to store %s: embedded NUL", key);
    return false;
  }
  return SetStr(key, value.c_str());
}
bool Nvs::Handle::SetBlob(const char* key, std::span<const uint8_t> value)
{
  return checkWrite(nvs_set_blob(m_handle, key, value.data(), value.size()), key);
}

bool Nvs::Handle::Erase(const char* key)
{
  esp_err_t err = nvs_erase_key(m_handle, key);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    return true;
  }
  return checkWrite(err, key);
}
bool Nvs::Handle::PurgeAll()
{
  // Erasing only marks the keys deleted, and purging only overwrites what is marked
  return checkWrite(nvs_erase_all(m_handle), "*") && checkWrite(nvs_purge_all(m_handle), "*");
}
bool Nvs::Handle::Commit()
{
  return checkWrite(nvs_commit(m_handle), "commit");
}

namespace {
  template<typename T, typename Getter>
  bool loadWith(Getter getter, const char* key, T& out, T defaultValue)
  {
    T value {};
    switch (getter(key, value)) {
      case Nvs::Result::Found:
        out = value;
        return true;
      case Nvs::Result::Missing:
        out = defaultValue;
        return true;
      case Nvs::Result::Error:
        return false;
    }
    return false;
  }
}  // namespace

bool Nvs::Load(const Handle& handle, const char* key, bool& out, bool defaultValue)
{
  uint8_t value = 0;
  switch (handle.GetU8(key, value)) {
    case Result::Found:
      out = value != 0;
      return true;
    case Result::Missing:
      out = defaultValue;
      return true;
    case Result::Error:
      return false;
  }
  return false;
}
bool Nvs::Load(const Handle& handle, const char* key, uint8_t& out, uint8_t defaultValue)
{
  return loadWith<uint8_t>([&](const char* k, uint8_t& v) { return handle.GetU8(k, v); }, key, out, defaultValue);
}
bool Nvs::Load(const Handle& handle, const char* key, int8_t& out, int8_t defaultValue)
{
  return loadWith<int8_t>([&](const char* k, int8_t& v) { return handle.GetI8(k, v); }, key, out, defaultValue);
}
bool Nvs::Load(const Handle& handle, const char* key, uint16_t& out, uint16_t defaultValue)
{
  return loadWith<uint16_t>([&](const char* k, uint16_t& v) { return handle.GetU16(k, v); }, key, out, defaultValue);
}
bool Nvs::Load(const Handle& handle, const char* key, int32_t& out, int32_t defaultValue)
{
  return loadWith<int32_t>([&](const char* k, int32_t& v) { return handle.GetI32(k, v); }, key, out, defaultValue);
}
bool Nvs::Load(const Handle& handle, const char* key, std::string& out, std::string_view defaultValue)
{
  std::string value;
  switch (handle.GetStr(key, value)) {
    case Result::Found:
      out = std::move(value);
      return true;
    case Result::Missing:
      out = defaultValue;
      return true;
    case Result::Error:
      return false;
  }
  return false;
}

bool Nvs::PurgeNamespace(const char* partition, const char* ns)
{
  // Looked up read-only first: a read-write open creates the namespace, which one that is not there must not do
  auto existing = Handle::OpenForLoad(partition, ns);
  if (!existing) {
    return false;
  }
  if (!existing->Exists()) {
    return true;
  }
  existing.reset();
  auto handle = Handle::OpenForWrite(partition, ns);
  return handle && handle->PurgeAll() && handle->Commit();
}
