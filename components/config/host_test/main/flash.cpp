#include <freertos/FreeRTOS.h>

#include "flash.h"

#include "unity.h"

#include <esp_partition.h>

#include <cstddef>

extern "C" {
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
      s_off = s_hit = true;
      return Verdict::Cut;
    }
    if (s_failCount != 0 && s_operations >= s_failFrom && s_operations < s_failFrom + s_failCount) {
      s_hit = true;
      return Verdict::Fail;
    }
    return Verdict::Go;
  }

  esp_err_t write(const esp_partition_t* partition, size_t offset, const void* data, size_t size)
  {
    const Verdict verdict = next();
    if (verdict == Verdict::Go) {
      return __real_esp_partition_write(partition, offset, data, size);
    }
    if (verdict == Verdict::Cut && s_tear != Flash::Tear::None) {
      TEST_ASSERT_EQUAL(ESP_OK, __real_esp_partition_write(partition, offset, data, s_tear == Flash::Tear::Half ? size / 2 : size));
    }
    return ESP_FAIL;
  }

  esp_err_t erase(const esp_partition_t* partition, size_t offset, size_t size)
  {
    const Verdict verdict = next();
    if (verdict == Verdict::Go) {
      return __real_esp_partition_erase_range(partition, offset, size);
    }
    if (verdict == Verdict::Fail || s_tear == Flash::Tear::None) {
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

  const esp_partition_t* find(const char* label)
  {
    const esp_partition_t* found = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, label);
    TEST_ASSERT_NOT_NULL(found);
    return found;
  }

  std::vector<uint8_t> read(const char* label)
  {
    const esp_partition_t* partition = find(label);
    std::vector<uint8_t> image(partition->size);
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_read(partition, 0, image.data(), image.size()));
    return image;
  }

  void restore(const char* label, const std::vector<uint8_t>& image)
  {
    const esp_partition_t* partition = find(label);
    TEST_ASSERT_EQUAL_size_t(partition->size, image.size());
    TEST_ASSERT_EQUAL(ESP_OK, __real_esp_partition_erase_range(partition, 0, partition->size));
    TEST_ASSERT_EQUAL(ESP_OK, __real_esp_partition_write(partition, 0, image.data(), image.size()));
  }
}  // namespace

extern "C" {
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
}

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

Flash::State Flash::Save()
{
  return {.shared = read("nvs"), .cfg = read("cfg")};
}

void Flash::Restore(const State& state)
{
  restore("nvs", state.shared);
  restore("cfg", state.cfg);
}
