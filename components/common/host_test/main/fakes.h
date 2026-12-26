#pragma once

// Control surface for the fakes behind the FreeRTOS and esp_timer mocks (fakes.cpp). Everything runs on the test thread.
#include <freertos/FreeRTOS.h>

#include <freertos/task.h>

#include <cstdint>
#include <functional>

namespace CommonFake {
  extern int64_t Now;                    // OpenShock::millis()
  extern bool FailTaskCreate;            // Make task creation fail
  extern int Notifications;              // Task notifications sent
  extern std::function<void()> OnDelay;  // Called on every vTaskDelay
  extern std::function<void()> OnStop;   // Called when StopTask() starts waiting

  /// @brief Runs the body of the task created last, on the test thread.
  void RunTask();
}  // namespace CommonFake
