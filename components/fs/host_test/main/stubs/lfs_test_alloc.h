#pragma once

// littlefs's configuration header (LFS_DEFINES) for the host tests: its allocations go through test_lfs_partition.cpp,
// which fails them on demand and catches a free of anything it did not hand out.
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
void* lfs_test_malloc(size_t size);
void lfs_test_free(void* p);
#ifdef __cplusplus
}
#endif

#define LFS_MALLOC(size) lfs_test_malloc(size)
#define LFS_FREE(p)      lfs_test_free(p)
