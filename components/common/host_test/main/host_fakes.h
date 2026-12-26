#pragma once

// Fakes behind ESP-IDF's CMock mocks for the concurrency and timing helpers (SimpleMutex, RateLimiter, TaskUtils,
// ManagedTask). host_fakes.cpp installs them before any static constructor runs.
//
// A task is a coroutine on its own stack: it runs only when a test (or a wait on the test thread) gives it a turn, and
// hands control back whenever it blocks, so a test decides exactly how start(), stop() and the body interleave. The
// test thread's vTaskDelay() advances the clock and gives every task one turn.
#include <cstddef>
#include <cstdint>

namespace HostFake {
  extern int64_t Now;           // OpenShock::millis() (esp_timer_get_time() / 1000)
  extern bool FailTaskCreate;   // Task creation returns an error
  extern bool TaskTouchedDead;  // A task that had already deleted itself was notified

  void Reset();

  /// @brief Lets every live task run until it blocks or exits.
  void RunTasks();
  /// @brief Tasks created and not yet deleted.
  std::size_t LiveTasks();
  /// @brief Mutexes currently held.
  int HeldMutexes();
}  // namespace HostFake
