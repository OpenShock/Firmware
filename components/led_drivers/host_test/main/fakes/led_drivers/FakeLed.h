#pragma once

#include <cstddef>
#include <cstdint>

// What the last calls left an LED driver with, and how often a pattern was (re)started
struct FakeLed {
  bool asleep         = false;
  const void* pattern = nullptr;
  size_t length       = 0;
  uint32_t brightness = 0;
  int starts          = 0;
  uint32_t firstMs    = 0;   // Duration of the pattern's first state
  uint32_t color[3]   = {};  // Its color, as the driver was given it (RGB only)

  void set(const void* newPattern, size_t newLength, uint32_t newFirstMs)
  {
    asleep  = false;
    pattern = newPattern;
    length  = newLength;
    firstMs = newFirstMs;
    ++starts;
  }
  void sleep()
  {
    asleep  = true;
    pattern = nullptr;
  }
};

extern FakeLed FakeMono;
extern FakeLed FakeRgb;
