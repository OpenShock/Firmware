// LfsPartition over a RAM partition, as the 1.x config import uses it: a read-only mount and a whole-file read, with
// each flash read and each allocation failing in turn. None of that may ever look like "there is no such file".
#include "unity.h"

#include "fs/LfsPartition.h"
#include "lfs_test_alloc.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <vector>

using OpenShock::LfsPartition;
using ReadResult = LfsPartition::ReadResult;

namespace {
  constexpr esp_partition_t kPartition {.size = 0x3000};
  std::vector<uint8_t> s_flash;
  std::set<void*> s_live;
  int s_reads       = 0;
  int s_failRead    = -1;  // the n-th read from now fails
  int s_allocs      = 0;
  int s_failAlloc   = -1;
  int s_badFrees    = 0;
  int s_flashWrites = 0;

  void disarm()
  {
    s_reads = s_allocs = 0;
    s_failRead = s_failAlloc = -1;
  }

  std::vector<uint8_t> config()
  {
    std::vector<uint8_t> data(1536);
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = static_cast<uint8_t>(i * 31);
    return data;
  }

  // A 1.x config partition with a 1.5 KiB config in it
  void makeImage()
  {
    disarm();
    s_flash.assign(kPartition.size, 0xFF);
    s_badFrees = 0;
    {
      LfsPartition fs;
      TEST_ASSERT_TRUE(fs.mount(&kPartition, true, /*formatOnFail=*/true));
      TEST_ASSERT_TRUE(fs.writeAll("/config", config()));
    }
    s_flashWrites = 0;
    disarm();
  }

  ReadResult readConfig(LfsPartition& fs, std::vector<uint8_t>& out)
  {
    out.clear();
    if (!fs.mount(&kPartition, false)) return ReadResult::Error;
    const ReadResult result = fs.readFile("/config", out);
    fs.unmount();
    return result;
  }
}  // namespace

extern "C" {
esp_err_t esp_partition_read(const esp_partition_t*, size_t offset, void* out, size_t size)
{
  if (s_reads++ == s_failRead) return ESP_FAIL;
  std::memcpy(out, &s_flash[offset], size);
  return ESP_OK;
}
esp_err_t esp_partition_write(const esp_partition_t*, size_t offset, const void* in, size_t size)
{
  ++s_flashWrites;
  for (size_t i = 0; i < size; ++i) s_flash[offset + i] &= static_cast<const uint8_t*>(in)[i];
  return ESP_OK;
}
esp_err_t esp_partition_erase_range(const esp_partition_t*, size_t offset, size_t size)
{
  ++s_flashWrites;
  std::memset(&s_flash[offset], 0xFF, size);
  return ESP_OK;
}

void* lfs_test_malloc(size_t size)
{
  if (s_allocs++ == s_failAlloc) return nullptr;
  void* p = std::malloc(size);
  s_live.insert(p);
  return p;
}
void lfs_test_free(void* p)
{
  if (p == nullptr) return;
  if (s_live.erase(p) == 0) {
    ++s_badFrees;
    return;
  }
  std::free(p);
}
}

TEST_CASE("A file, and no such file", "[fs][lfs_partition]")
{
  makeImage();
  LfsPartition fs;
  std::vector<uint8_t> out;
  TEST_ASSERT_TRUE(fs.readFile("/config", out) == ReadResult::Error);  // not mounted
  TEST_ASSERT_TRUE(fs.mount(&kPartition, false));
  TEST_ASSERT_TRUE(fs.readFile("/config", out) == ReadResult::Ok);
  TEST_ASSERT_TRUE(out == config());
  TEST_ASSERT_TRUE(fs.readFile("/other", out) == ReadResult::NotFound);
  TEST_ASSERT_TRUE(out.empty());
  TEST_ASSERT_EQUAL_INT(0, s_flashWrites);
}

TEST_CASE("No failed flash read or allocation reads as a missing file", "[fs][lfs_partition]")
{
  makeImage();
  std::vector<uint8_t> out;
  {
    LfsPartition fs;
    TEST_ASSERT_TRUE(readConfig(fs, out) == ReadResult::Ok);
  }
  const int reads = s_reads, allocs = s_allocs;
  TEST_ASSERT_GREATER_THAN_INT(0, reads);
  TEST_ASSERT_GREATER_THAN_INT(3, allocs);

  for (int i = 0; i < reads + allocs; ++i) {
    disarm();
    (i < reads ? s_failRead : s_failAlloc) = i < reads ? i : i - reads;
    char msg[48];
    std::snprintf(msg, sizeof(msg), "%s %d", i < reads ? "read" : "allocation", i < reads ? i : i - reads);

    LfsPartition fs;
    TEST_ASSERT_TRUE_MESSAGE(readConfig(fs, out) == ReadResult::Error, msg);
    TEST_ASSERT_TRUE_MESSAGE(out.empty(), msg);

    // And it is only a failed try: the same object reads it the next time
    disarm();
    TEST_ASSERT_TRUE_MESSAGE(readConfig(fs, out) == ReadResult::Ok, msg);
    TEST_ASSERT_TRUE_MESSAGE(out == config(), msg);
  }
  TEST_ASSERT_EQUAL_INT(0, s_flashWrites);
  TEST_ASSERT_EQUAL_INT(0, s_badFrees);
  TEST_ASSERT_TRUE(s_live.empty());
}

TEST_CASE("Mounting an object again never frees buffers of the mount before", "[fs][lfs_partition]")
{
  makeImage();
  for (int alloc = 0; alloc < 3; ++alloc) {
    LfsPartition fs;
    disarm();
    TEST_ASSERT_TRUE(fs.mount(&kPartition, false));
    fs.unmount();
    disarm();
    s_failAlloc = alloc;
    TEST_ASSERT_FALSE(fs.mount(&kPartition, false));
  }
  // A mount that fails, then the format, then its mount
  for (int alloc = 0; alloc < 9; ++alloc) {
    s_flash.assign(kPartition.size, 0xFF);
    LfsPartition fs;
    disarm();
    s_failAlloc = alloc;
    (void)fs.mount(&kPartition, true, /*formatOnFail=*/true);
  }
  disarm();
  TEST_ASSERT_EQUAL_INT(0, s_badFrees);
  TEST_ASSERT_TRUE(s_live.empty());
}
