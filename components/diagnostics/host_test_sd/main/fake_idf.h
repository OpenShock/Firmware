#pragma once

#include <cstdint>

// Controls of the fakes in stubs/.
namespace FakeIdf {
  extern int64_t nowMs;
  extern bool cardDetect;            // Whether the card-detect switch sees a card, whatever its polarity
  extern void (*runTask)();          // One step of the storage task, run while another task waits. nullptr: it is stuck
  extern void (*shutdownHandler)();  // As registered
}  // namespace FakeIdf
