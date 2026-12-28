#pragma once

#include <cstdlib>

#define MALLOC_CAP_INTERNAL 0

inline void* heap_caps_malloc(std::size_t size, unsigned)
{
  return std::malloc(size);
}
inline void heap_caps_free(void* p)
{
  std::free(p);
}
