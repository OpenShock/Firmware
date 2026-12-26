#pragma once

#include <atomic>
#include <cstdint>

// A clock the tests move.
namespace OpenShock {
  inline std::atomic<int64_t> g_fakeMillis = 0;

  inline int64_t millis()
  {
    return g_fakeMillis.load();
  }
  inline int64_t micros()
  {
    return millis() * 1000;
  }
}  // namespace OpenShock
