#pragma once

#include <cstdint>

inline uint32_t esp_random()
{
  static uint32_t s_next = 0x1000;
  return ++s_next;
}
