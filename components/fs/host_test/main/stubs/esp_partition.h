#pragma once

// Host-test stand-in for esp_partition: what LfsPartition.cpp uses of it, implemented by test_lfs_partition.cpp over
// RAM so that any access can be made to fail.
#include <esp_err.h>

#include <stddef.h>
#include <stdint.h>

typedef struct {
  uint32_t size;
} esp_partition_t;

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t esp_partition_read(const esp_partition_t* partition, size_t offset, void* out, size_t size);
esp_err_t esp_partition_write(const esp_partition_t* partition, size_t offset, const void* in, size_t size);
esp_err_t esp_partition_erase_range(const esp_partition_t* partition, size_t offset, size_t size);
#ifdef __cplusplus
}
#endif
