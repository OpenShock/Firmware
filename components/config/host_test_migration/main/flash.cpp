#include <freertos/FreeRTOS.h>

#include "flash.h"

#include "unity.h"

#include <algorithm>
#include <cstring>
#include <utility>

extern "C" {
const esp_partition_t* __real_esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype, const char* label);
esp_err_t __real_esp_partition_write(const esp_partition_t* partition, size_t offset, const void* data, size_t size);
esp_err_t __real_esp_partition_erase_range(const esp_partition_t* partition, size_t offset, size_t size);
}

namespace {
  constexpr std::size_t kSector = 4096;

  int s_operations   = 0;
  int s_cutAt        = 0;
  int s_failFrom     = 0;
  int s_failCount    = 0;
  bool s_off         = false;
  bool s_hit         = false;
  bool s_failed      = false;
  Flash::Tear s_tear = Flash::Tear::None;

  enum class Verdict {
    Go,
    Fail,
    Cut
  };

  Verdict next()
  {
    if (s_off) {
      return Verdict::Fail;
    }
    ++s_operations;
    if (s_cutAt != 0 && s_operations == s_cutAt) {
      s_off = s_hit = s_failed = true;
      return Verdict::Cut;
    }
    if (s_failCount != 0 && s_operations >= s_failFrom && s_operations < s_failFrom + s_failCount) {
      s_hit = s_failed = true;
      return Verdict::Fail;
    }
    return Verdict::Go;
  }

  esp_err_t write(const esp_partition_t* partition, size_t offset, const void* data, size_t size)
  {
    switch (next()) {
      case Verdict::Go:
        return __real_esp_partition_write(partition, offset, data, size);
      case Verdict::Fail:
        return ESP_FAIL;
      case Verdict::Cut:
        break;
    }
    if (s_tear != Flash::Tear::None) {
      TEST_ASSERT_EQUAL(ESP_OK, __real_esp_partition_write(partition, offset, data, s_tear == Flash::Tear::Half ? size / 2 : size));
    }
    return ESP_FAIL;
  }

  esp_err_t erase(const esp_partition_t* partition, size_t offset, size_t size)
  {
    switch (next()) {
      case Verdict::Go:
        return __real_esp_partition_erase_range(partition, offset, size);
      case Verdict::Fail:
        return ESP_FAIL;
      case Verdict::Cut:
        break;
    }
    if (s_tear == Flash::Tear::None) {
      return ESP_FAIL;
    }
    // Sector by sector from the front, half of them; an odd one is left half erased
    const std::size_t done = s_tear == Flash::Tear::Half ? size / 2 : size;
    for (std::size_t at = 0; at < done; at += kSector) {
      std::vector<uint8_t> rest;
      if (done - at < kSector) {
        rest.resize(kSector - (done - at));
        TEST_ASSERT_EQUAL(ESP_OK, esp_partition_read(partition, offset + done, rest.data(), rest.size()));
      }
      TEST_ASSERT_EQUAL(ESP_OK, __real_esp_partition_erase_range(partition, offset + at, kSector));
      if (!rest.empty()) {
        TEST_ASSERT_EQUAL(ESP_OK, __real_esp_partition_write(partition, offset + done, rest.data(), rest.size()));
      }
    }
    return ESP_FAIL;
  }

  // `config` with the type, subtype and label the table rewrite gives it
  const esp_partition_t* cfg()
  {
    static esp_partition_t s_cfg = [] {
      esp_partition_t entry = *__real_esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "config");
      entry.subtype         = ESP_PARTITION_SUBTYPE_DATA_NVS;
      memset(entry.label, 0, sizeof(entry.label));
      memcpy(entry.label, "cfg", 3);
      return entry;
    }();
    return &s_cfg;
  }
}  // namespace

extern "C" {
const esp_partition_t* __wrap_esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype, const char* label)
{
  if (Flash::retyped && label != nullptr) {
    if (strcmp(label, "config") == 0) return nullptr;
    if (strcmp(label, "cfg") == 0) return type == cfg()->type && subtype == cfg()->subtype ? cfg() : nullptr;
  }
  return __real_esp_partition_find_first(type, subtype, label);
}

esp_err_t __wrap_esp_partition_write(const esp_partition_t* partition, size_t offset, const void* data, size_t size)
{
  return write(partition, offset, data, size);
}

esp_err_t __wrap_esp_partition_write_raw(const esp_partition_t* partition, size_t offset, const void* data, size_t size)
{
  return write(partition, offset, data, size);
}

esp_err_t __wrap_esp_partition_erase_range(const esp_partition_t* partition, size_t offset, size_t size)
{
  return erase(partition, offset, size);
}

// The pauses before a retry and before the table write: nothing here needs the time
void __wrap_vTaskDelay(TickType_t)
{
}

[[noreturn]] void __wrap_esp_restart(void)
{
  throw Flash::Restarted {};
}
}

bool Flash::retyped = false;

void Flash::PowerOn()
{
  s_operations = s_cutAt = s_failFrom = s_failCount = 0;
  s_off                                             = false;
}

void Flash::CutPowerAt(int operation, Tear tear)
{
  PowerOn();
  s_hit   = false;
  s_cutAt = operation;
  s_tear  = tear;
}

void Flash::FailAt(int operation, int count)
{
  PowerOn();
  s_hit       = false;
  s_failFrom  = operation;
  s_failCount = count;
}

bool Flash::PowerIsOff()
{
  return s_off;
}

bool Flash::WasHit()
{
  return s_hit;
}

bool Flash::TakeFailed()
{
  return std::exchange(s_failed, false);
}

const esp_partition_t* Flash::Shared()
{
  return __real_esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs");
}

const esp_partition_t* Flash::Config()
{
  return retyped ? cfg() : __real_esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "config");
}

Flash::Image Flash::Read(const esp_partition_t* partition)
{
  Image image(partition->size);
  TEST_ASSERT_EQUAL(ESP_OK, esp_partition_read(partition, 0, image.data(), image.size()));
  return image;
}

void Flash::Write(const esp_partition_t* partition, const Image& image)
{
  TEST_ASSERT_EQUAL_size_t(partition->size, image.size());
  TEST_ASSERT_EQUAL(ESP_OK, __real_esp_partition_erase_range(partition, 0, partition->size));
  TEST_ASSERT_EQUAL(ESP_OK, __real_esp_partition_write(partition, 0, image.data(), image.size()));
}

Flash::State Flash::Save()
{
  return {.shared = Read(Shared()), .config = Read(Config()), .retyped = retyped};
}

void Flash::Restore(const State& state)
{
  retyped = state.retyped;
  Write(Shared(), state.shared);
  Write(Config(), state.config);
}

bool Flash::Holds(const esp_partition_t* partition, const std::string& text)
{
  const Image image = Read(partition);
  return std::search(image.begin(), image.end(), text.begin(), text.end()) != image.end();
}
