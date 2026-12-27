#pragma once

// Control surface for the fakes behind ESP-IDF's CMock mocks (implemented in
// host_fakes.cpp, which installs them as the mocks' callbacks before any static
// constructor runs).
//
// Tasks never run on their own: TaskCreate* only records them, and RunTask() calls
// the task body synchronously on the test thread. Inside RunTask(), a fake queue
// receive that would block forever (portMAX_DELAY on an empty queue), or that exceeds
// the run's idle budget, throws TaskBlocked to unwind the task loop back into
// RunTask(). Outside RunTask() (the test thread itself, e.g. a destructor draining a
// queue) an empty receive just times out; one that would block forever fails the test.
// A timed receive on an empty queue advances the fake clock by its timeout (inside a
// task, a zero-timeout poll by 1 ms), and every RMT frame advances it by RmtFrameMs, so
// task loops replay deterministically.
#include "estop/EStopConfig.h"
#include "estop/EStopState.h"
#include "events/Events.h"
#include "radio/RFConfig.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace HostFake {
  struct TaskBlocked { };

  struct Transmission {
    int64_t at;                     // Fake clock when the frame was handed to RMT
    std::vector<uint32_t> symbols;  // rmt_symbol_word_t::val of every symbol in the frame
  };

  extern int64_t Now;                                     // OpenShock::millis() (esp_timer_get_time() / 1000)
  extern bool EStopped;                                   // EStopManager::IsEStopped()
  extern int64_t RmtFrameMs;                              // Fake clock advance per transmitted frame
  extern bool FailRmtChannel;                             // Make rmt_new_tx_channel fail (RFTransmitter::ok() == false)
  extern bool FailRmtTransmit;                            // Make rmt_transmit fail immediately (nothing is recorded)
  extern bool FailRmtWait;                                // Make rmt_tx_wait_all_done time out
  extern bool FailRmtEnable;                              // Make rmt_enable fail
  extern bool FailConfigSave;                             // Make the pin and E-Stop config setters fail, leaving the value as it was
  extern bool FailEventPost;                              // Make esp_event_post fail (after its timeout), as with a full event queue
  extern int GpioLevel;                                   // gpio_get_level() of any pin
  extern std::vector<OpenShock::EStopState> EStopEvents;  // Payloads of the posted OPENSHOCK_EVENT_ESTOP_STATE_CHANGED
  extern std::vector<gpio_num_t> InputPins;               // Pins gpio_config() set up and gpio_reset_pin() didn't release
  extern int TaskDelays;                                  // vTaskDelay calls since Reset()
  extern std::vector<Transmission> Transmissions;
  extern std::function<void()> OnIdle;                    // Called on every empty queue receive inside RunTask()
  extern std::function<void()> OnTransmit;                // Called after every recorded RMT frame
  extern std::function<void()> OnDelay;                   // Called on every vTaskDelay
  extern std::function<void()> OnTick;                    // Called on every xTaskDelayUntil, once the clock has moved
  extern std::function<void()> OnDrain;                   // Called on every queue receive outside RunTask()
  extern OpenShock::Config::RFConfig RfConfig;
  extern OpenShock::Config::EStopConfig EStopCfg;
  extern OpenShock::Config::LatchLoad StoredLatch;      // The E-Stop latch on flash. Not touched by Reset().
  extern OpenShock::Config::LatchSave LatchSaveResult;  // What saving it comes to; stored only when Saved
  extern int LatchSaves;                                // Attempts to save it since Reset()
  extern esp_event_handler_t EStopHandler;  // Handler registered for OPENSHOCK_EVENT_ESTOP_STATE_CHANGED

  /// @brief Clears recorded frames and hooks and releases the e-stop. Queues and tasks are owned by the code under test.
  void Reset();

  size_t QueueLength(QueueHandle_t queue);
  size_t LiveQueueCount();
  QueueHandle_t NewestQueue();

  /// @brief Newest task whose name starts with namePrefix and has not been stopped, or nullptr.
  TaskHandle_t FindTask(const char* namePrefix);
  bool TaskStopped(TaskHandle_t task);

  /// @brief Calls the handlers registered for `base`, as the event loop does.
  void Dispatch(esp_event_base_t base, int32_t id, void* data);

  /// @brief Runs the pending one-shot esp_timer, if any. Returns whether there was one.
  bool FireTimer();

  /// @brief Runs the task body until it returns (true) or would block (false). idleBudget bounds how many empty queue receives it may make.
  bool RunTask(TaskHandle_t task, int idleBudget);
}  // namespace HostFake
