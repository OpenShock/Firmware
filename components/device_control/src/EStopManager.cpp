#include <freertos/FreeRTOS.h>

#include "estop/EStopManager.h"

const char* const TAG = "EStopManager";

#include "Chipset.h"
#include "CommandHandler.h"
#include "estop/EStopConfig.h"
#include "estop/EStopStateMachine.h"
#include "events/Events.h"
#include "Logging.h"
#include "PinOwnership.h"  // Private, next to this file
#include "SimpleMutex.h"
#include "Temporal.h"
#include "util/ManagedTask.h"

#include <driver/gpio.h>
#include <esp_timer.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <freertos/timers.h>

#include <algorithm>
#include <atomic>
#include <cstdint>

using namespace OpenShock;

// Lock order: PinOwnership::g_mutex before s_estopMutex
static OpenShock::SimpleMutex s_estopMutex = {};
// Guarded via Mutex
static ManagedTask s_estopTask(TAG, "EStop task");
static gpio_num_t s_estopPin = GPIO_NUM_NC;  // Captured by value when the task starts

// Wrapped in atomics as they're read (or set via public methods) by Tasks potentially running on other cores.
static std::atomic<int64_t> s_estopActivatedAt = 0;  // When == 0, EStop not active. When != 0, EStop is active.
// Mirrors `s_estopActivatedAt != 0` for IsEStopped(), which runs on every command and every RF frame:
// std::atomic<int64_t> isn't lock-free on these chips (every access takes a global spinlock), a bool is.
// Set no later than the timestamp and cleared with it, so IsEStopped() never reports clear while it is set.
static std::atomic<bool> s_estopActive = false;
// A software trigger not yet taken over by the task. IsEStopped() reports it at once, so the trigger needs no lock
// and doesn't wait for the next tick.
static std::atomic<bool> s_externallyTriggered = false;

static bool s_estopInitialized = false;

// What the config store holds of the E-Stop latch (Config::SaveEStopLatched), as far as is known. Written by Init()
// before the task starts, then by the task, or under s_estopMutex while no task runs. Unknown during a write and after
// one that failed: either may have reached flash.
enum class StoredLatch : uint8_t {
  Unknown,
  Released,
  Latched,
};
static std::atomic<StoredLatch> s_storedLatch    = StoredLatch::Unknown;
static constexpr TickType_t kDisableStoreTimeout = pdMS_TO_TICKS(1000);
static constexpr int64_t kStoreRetryMs           = 1000;  // After a failed write. A busy store is tried again on the next sample.

// The state listeners were last told about. Outlives the task, so a post that failed is made up for by whoever runs next.
// Written by the manager task, or under s_estopMutex while no task runs.
static std::atomic<EStopState> s_publishedState = EStopState::Idle;
static esp_timer_handle_t s_publishRetryTimer   = nullptr;  // Created under the mutex on first use, then never changed
static constexpr uint64_t kPublishRetryUs       = 50'000;

// Publishes `state` unless listeners already know it. Never waits: the caller samples the E-Stop, and a full event queue
// must not keep it from seeing the next press. Returns false if it has to be tried again.
static bool estopmgr_publishState(EStopState state)
{
  static std::atomic<bool> failing = false;

  if (state == s_publishedState.load()) {
    return true;  // No state change -> no event
  }

  // Post the current state as the event payload
  esp_err_t err = esp_event_post(OPENSHOCK_EVENTS, OPENSHOCK_EVENT_ESTOP_STATE_CHANGED, &state, sizeof(state), 0);
  if (err != ESP_OK) {
    if (!failing.exchange(true)) {  // Once per run of failures: this is retried every few milliseconds
      OS_LOGE(TAG, "Failed to publish EStop event, retrying: %s", esp_err_to_name(err));
    }
    return false;
  }

  failing.store(false);
  s_publishedState.store(state);
  return true;
}

static void estopmgr_latchWithoutTask();
static void estopmgr_publishWithoutTask();

// Makes the stored latch match `latched`. True once it does.
static bool estopmgr_storeLatch(bool latched, TickType_t timeout = 0)
{
  static std::atomic<bool> failing = false;

  const StoredLatch wanted = latched ? StoredLatch::Latched : StoredLatch::Released;
  const StoredLatch stored = s_storedLatch.load();
  if (stored == wanted) {
    return true;
  }

  s_storedLatch.store(StoredLatch::Unknown);
  switch (Config::SaveEStopLatched(latched, timeout)) {
    case Config::LatchSave::Saved:
      failing.store(false);
      s_storedLatch.store(wanted);
      return true;
    case Config::LatchSave::Busy:
      s_storedLatch.store(stored);  // Nothing was written
      return false;
    case Config::LatchSave::Failed:
      break;
  }
  if (!failing.exchange(true)) {  // Once per run of failures
    OS_LOGE(TAG, "Failed to store the EStop latch, retrying");
  }
  return false;
}

// Samples the estop at a fixed rate and updates internal state + events
static void estopmgr_managerTask(gpio_num_t estopPin)
{
  EStopStateMachine machine;

  // Carry over an E-Stop latched while no task was running (software trigger, or stored before a restart); it must be
  // cleared with the button.
  int64_t latchedAt = s_estopActivatedAt.load(std::memory_order_relaxed);
  if (latchedAt != 0) {
    machine.Trigger(latchedAt);
  }

  // On the task watchdog for as long as it samples: a wedged sampler means the kill switch silently stops working.
  // Fed every 5 ms sample, so only a real hang (not a slow post or log) can trip it.
  TaskUtils::TaskWatchdog watchdog;

  int64_t nextStore = 0;

  // Check if killing manager was requested, continue looping otherwise
  TickType_t lastWake = xTaskGetTickCount();
  while (!s_estopTask.stopRequested()) {
    watchdog.feed();
    // Fixed rate: the debounce and hold timings (EStopStateMachine) assume samples this far apart, whatever the loop
    // body costs
    if (xTaskDelayUntil(&lastWake, pdMS_TO_TICKS(CONFIG_OPENSHOCK_ESTOP_POLL_INTERVAL_MS)) == pdFALSE) {
      // Overran the interval. Restart the schedule from here: catching up would take the missed samples back to back,
      // and the debounce would see a few microseconds as its whole 65 ms.
      lastWake = xTaskGetTickCount();
    }

    // Get current time
    int64_t now = OpenShock::millis();

    // Handle external trigger: forcibly set the E-Stop active, otherwise sample the EStop input.
    bool triggered = s_externallyTriggered.load();
    if (triggered) {
      machine.Trigger(now);
    } else {
      machine.Sample(gpio_get_level(estopPin), now);
    }

    // This task is the only writer while it runs; mirror before publishing so consumers see the new state.
    s_estopActivatedAt.store(machine.activatedAt());
    s_estopActive.store(machine.activatedAt() != 0);

    // Cleared only once the activation is mirrored, so IsEStopped() never sees neither
    if (triggered) {
      s_externallyTriggered.store(false);
    }

    estopmgr_publishState(machine.state());  // If it fails, the next tick tries again with the state of then

    // Only once it is in effect and published: a slow flash write must not delay either
    const bool latched = machine.activatedAt() != 0;
    if (now >= nextStore && !estopmgr_storeLatch(latched) && s_storedLatch.load() == StoredLatch::Unknown) {
      nextStore = now + kStoreRetryMs;
    }
  }

  // An active E-Stop survives the stop: s_estopActivatedAt stays set, and the next task takes it over (or, with no
  // task, it stays latched until reboot). Clearing it here would release it without the hold-to-clear.
  // estopmgr_taskStop() publishes what is left.
}

// Configures `pin`, saved or already checked by SetEStopPin, as an EStop input. Does not touch s_estopPin
// or any other pin; caller owns the s_estopPin assignment and old-pin release.
static bool estopmgr_configurePin(gpio_num_t pin)
{
  if (!OpenShock::IsValidSavedInputPin(pin)) {
    OS_LOGE(TAG, "Invalid EStop pin: %hhi", static_cast<int8_t>(pin));
    return false;
  }
  if (!OpenShock::HasInternalPullUp(pin)) {
    OS_LOGW(TAG, "EStop pin %hhi has no internal pull-up, the EStop is unreliable without an external one", static_cast<int8_t>(pin));
  }

  // Configure the new pin
  gpio_config_t io_conf = {
    .pin_bit_mask = 1ULL << pin,
    .mode         = GPIO_MODE_INPUT,
    .pull_up_en   = GPIO_PULLUP_ENABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type    = GPIO_INTR_DISABLE,
  };

  esp_err_t err = gpio_config(&io_conf);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to configure EStop pin: %s", esp_err_to_name(err));
    return false;
  }

  return true;
}

static void estopmgr_releasePin(gpio_num_t pin)
{
  if (pin == GPIO_NUM_NC) {
    return;
  }

  esp_err_t err = gpio_reset_pin(pin);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to reset old EStop pin: %s", esp_err_to_name(err));
  }
}

static bool estopmgr_taskStart()
{
  if (s_estopTask.running()) {
    OS_LOGW(TAG, "Tried to enable EStop manager, but was already running");
    return true;
  }

  if (s_estopPin == GPIO_NUM_NC) {
    gpio_num_t pin = OpenShock::Config::GetEStopGpioPin();
    if (pin == GPIO_NUM_NC) {
      OS_LOGW(TAG, "No valid pin is defined, refusing to start task");
      return false;
    }

    if (!estopmgr_configurePin(pin)) {
      return false;
    }

    s_estopPin = pin;
  }

  // The pin is captured by value, so the task keeps sampling the pin it was started with even if s_estopPin changes.
  gpio_num_t pin = s_estopPin;
  if (!s_estopTask.start(TAG, CONFIG_OPENSHOCK_ESTOP_TASK_STACK_SIZE, CONFIG_OPENSHOCK_ESTOP_TASK_PRIORITY, 1, [pin] { estopmgr_managerTask(pin); })) {
    OS_LOGE(TAG, "Failed to create EStop event handler task");
    return false;
  }

  return true;
}

static void estopmgr_taskStop()
{
  if (!s_estopTask.running()) {
    return;
  }

  s_estopTask.stop();

  // The task left s_estopActivatedAt set if it was active (see estopmgr_managerTask). A software trigger that arrived
  // while it was shutting down was never consumed; don't lose it.
  if (s_externallyTriggered.load()) {
    estopmgr_latchWithoutTask();
  }
  estopmgr_publishWithoutTask();
}

// Requires s_estopMutex. Before the task starts, which takes an active E-Stop over.
static void estopmgr_restoreLatch()
{
  switch (Config::LoadEStopLatched()) {
    case Config::LatchLoad::Released:
      s_storedLatch.store(StoredLatch::Released);
      return;
    case Config::LatchLoad::Latched:
      s_storedLatch.store(StoredLatch::Latched);
      break;
    case Config::LatchLoad::Unreadable:
      break;
  }

  OS_LOGW(TAG, "EStop was active before the restart, keeping it active until it is cleared");
  estopmgr_latchWithoutTask();
}

bool EStopManager::Init()
{
  if (s_estopInitialized) {
    return true;
  }
  s_estopInitialized = true;

  const Config::EStopConfig cfg = OpenShock::Config::GetEStopConfig();

  OpenShock::ScopedLock pinLock(&PinOwnership::g_mutex);
  OpenShock::ScopedLock lock__(&s_estopMutex);

  estopmgr_restoreLatch();

  if (!cfg.enabled) {
    return true;
  }

  // The E-Stop wins any conflict: CommandHandler::Init keeps RF off its pin, an LED there goes dark
  if (PinOwnership::IsLedPin(cfg.gpioPin)) {
    OS_LOGE(TAG, "EStop pin %hhi is also a status LED pin. Set another EStop pin", static_cast<int8_t>(cfg.gpioPin));
  }

  if (!estopmgr_configurePin(cfg.gpioPin)) {
    return false;
  }

  s_estopPin = cfg.gpioPin;

  return estopmgr_taskStart();
}

// Requires both locks. Whether RF or a status LED has this pin.
static bool estopmgr_pinInUse(gpio_num_t pin)
{
  if (PinOwnership::IsRfPin(pin)) {
    OS_LOGE(TAG, "Pin %hhi is the RF TX pin, refusing to use it for the EStop", static_cast<int8_t>(pin));
    return true;
  }
  if (PinOwnership::IsLedPin(pin)) {
    OS_LOGE(TAG, "Pin %hhi is a status LED pin, refusing to use it for the EStop", static_cast<int8_t>(pin));
    return true;
  }
  return false;
}

// Requires s_estopMutex. Starts the task again after a change was called off, on the pin in s_estopPin.
static void estopmgr_taskRestore()
{
  if (!estopmgr_taskStart()) {
    // Task is gone and we can't bring it back, so no pin is sampled. Fail safe: latch until reboot, which restarts
    // the task on the pin in config.
    OS_LOGE(TAG, "Failed to restart EStop task, latching EStop until reboot");
    estopmgr_latchWithoutTask();
  }
}

static bool estopmgr_enable()
{
  if (!s_estopTask.running()) {
    const gpio_num_t pin = s_estopPin != GPIO_NUM_NC ? s_estopPin : Config::GetEStopGpioPin();
    if (pin == GPIO_NUM_NC) {
      OS_LOGW(TAG, "No valid pin is defined, refusing to enable EStop");
      return false;
    }
    if (estopmgr_pinInUse(pin)) {
      return false;
    }
  }

  if (!Config::SetEStopEnabled(true)) {
    OS_LOGE(TAG, "Failed to save EStop enabled state to config");
    return false;
  }

  if (!s_estopTask.running() && !estopmgr_taskStart()) {
    if (!Config::SetEStopEnabled(false)) {
      OS_LOGE(TAG, "Failed to restore EStop enabled state in config, it will be enabled after a reboot");
    }
    return false;
  }

  return true;
}

static bool estopmgr_disable()
{
  // Without its task an active EStop can't be cleared with the button any more.
  if (EStopManager::IsEStopped()) {
    OS_LOGW(TAG, "Refusing to disable EStop while it is active");
    return false;
  }

  // Saved first: as long as that fails, the kill switch has to keep working
  if (!Config::SetEStopEnabled(false)) {
    OS_LOGE(TAG, "Failed to save EStop enabled state to config");
    return false;
  }

  if (!s_estopTask.running()) {
    return true;
  }
  estopmgr_taskStop();

  // Pressed or triggered while the task stopped: keep it, so it can be cleared. The stored latch goes first: left behind,
  // it would stop the hub on the next boot, with no button to clear it.
  const bool stopped = EStopManager::IsEStopped();
  if (stopped || !estopmgr_storeLatch(false, kDisableStoreTimeout)) {
    OS_LOGW(TAG, "%s, keeping it enabled", stopped ? "EStop activated while disabling it" : "Failed to clear the stored EStop latch");
    if (!Config::SetEStopEnabled(true)) {
      OS_LOGE(TAG, "Failed to restore EStop enabled state in config, it will be disabled after a reboot");
    }
    estopmgr_taskRestore();
    return false;
  }

  return true;
}

bool EStopManager::SetEStopEnabled(bool enabled)
{
  OpenShock::ScopedLock pinLock(&PinOwnership::g_mutex);
  OpenShock::ScopedLock lock__(&s_estopMutex);

  return enabled ? estopmgr_enable() : estopmgr_disable();
}

bool EStopManager::SetEStopPin(gpio_num_t pin)
{
  OpenShock::ScopedLock pinLock(&PinOwnership::g_mutex);
  OpenShock::ScopedLock lock__(&s_estopMutex);

  // Saved even though nothing changes, in case config disagrees with the live pin
  if (pin != GPIO_NUM_NC && pin == s_estopPin) {
    return Config::SetEStopGpioPin(pin);
  }

  if (!OpenShock::IsValidInputPin(pin)) {
    OS_LOGE(TAG, "Invalid EStop pin: %hhi", static_cast<int8_t>(pin));
    return false;
  }
  if (!OpenShock::HasInternalPullUp(pin)) {
    OS_LOGE(TAG, "Pin %hhi has no internal pull-up, refusing to use it for the EStop: a floating input can miss a press", static_cast<int8_t>(pin));
    return false;
  }
  if (estopmgr_pinInUse(pin)) {
    return false;
  }

  // An active EStop has to be cleared with the button it was raised with.
  if (EStopManager::IsEStopped()) {
    OS_LOGW(TAG, "Refusing to change EStop pin while EStop is active");
    return false;
  }

  // Configure and save the new pin before touching anything else. If either fails the
  // running task keeps sampling the old pin and the manager stays healthy.
  if (!estopmgr_configurePin(pin)) {
    return false;
  }
  if (!Config::SetEStopGpioPin(pin)) {
    OS_LOGE(TAG, "Failed to save EStop pin to config");
    estopmgr_releasePin(pin);
    return false;
  }

  const gpio_num_t oldPin = s_estopPin;

  if (!s_estopTask.running()) {
    s_estopPin = pin;
    estopmgr_releasePin(oldPin);
    return true;
  }

  // Stop the task before swapping s_estopPin so the global can't disagree
  // with what the task is actually reading.
  estopmgr_taskStop();

  if (EStopManager::IsEStopped()) {
    OS_LOGW(TAG, "EStop activated while changing its pin, keeping the old one");
  } else {
    s_estopPin = pin;
    if (estopmgr_taskStart()) {
      estopmgr_releasePin(oldPin);
      return true;
    }
    s_estopPin = oldPin;
  }

  // Back to the old pin, which is still configured as an input
  if (!Config::SetEStopGpioPin(oldPin)) {
    OS_LOGE(TAG, "Failed to restore EStop pin in config, pin %hhi will be used after a reboot", static_cast<int8_t>(pin));
  }
  estopmgr_releasePin(pin);
  estopmgr_taskRestore();
  return false;
}

bool EStopManager::IsEStopped()
{
  // The trigger first: the task clears it only after setting s_estopActive, so the other order could miss both
  return s_externallyTriggered.load() || s_estopActive.load();
}

bool EStopManager::RestartKeepsEStop()
{
  return !IsEStopped() || s_storedLatch.load() == StoredLatch::Latched;
}

void EStopManager::WaitUntilRestartSafe()
{
  if (RestartKeepsEStop()) {
    return;
  }
  OS_LOGW(TAG, "Holding back the restart until the active EStop is stored or cleared");
  while (!RestartKeepsEStop()) {
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

int64_t EStopManager::LastEStopped()
{
  return s_estopActivatedAt.load(std::memory_order_relaxed);
}

// Requires s_estopMutex. Activates the E-Stop directly when no manager task is running to pick up the trigger.
// Without a task there is no button to clear it, so it stays active until reboot or until a task (with a pin)
// takes it over and the button is held to clear it.
static void estopmgr_latchWithoutTask()
{
  // Keeps the original activation time if it is already active
  int64_t expected = 0;
  s_estopActivatedAt.compare_exchange_strong(expected, std::max<int64_t>(OpenShock::millis(), 1));  // 0 is "not active"
  s_estopActive.store(true);
  s_externallyTriggered.store(false);  // Taken over by the latch

  estopmgr_publishWithoutTask();
}

static void estopmgr_publishRetry(void*);

// Requires s_estopMutex and no running task. Publishes the state the E-Stop is left in, from a timer if the event queue
// is full: with no task there is nothing else to try again, and the LED would never show that RF is blocked.
static void estopmgr_publishWithoutTask()
{
  if (estopmgr_publishState(s_estopActive.load() ? EStopState::Active : EStopState::Idle)) {
    return;
  }

  if (s_publishRetryTimer == nullptr) {
    esp_timer_create_args_t args = {};
    args.callback                = estopmgr_publishRetry;
    args.name                    = "estop_publish";

    esp_err_t err = esp_timer_create(&args, &s_publishRetryTimer);
    if (err != ESP_OK) {
      OS_LOGE(TAG, "Failed to create EStop publish timer: %s", esp_err_to_name(err));
      s_publishRetryTimer = nullptr;
      return;
    }
  }
  esp_timer_start_once(s_publishRetryTimer, kPublishRetryUs);  // ESP_ERR_INVALID_STATE if already pending: fine
}

static void estopmgr_publishRetry(void*)
{
  // Runs on the esp_timer task, which must not wait for a pin change to finish
  OpenShock::ScopedTryLock lock__(&s_estopMutex, 0);
  if (!lock__.isLocked()) {
    esp_timer_start_once(s_publishRetryTimer, kPublishRetryUs);
    return;
  }

  if (!s_estopTask.running()) {  // A running task publishes by itself
    estopmgr_publishWithoutTask();
  }
}

void EStopManager::SoftwareTrigger()
{
  // In effect immediately through IsEStopped(), without waiting on s_estopMutex (held across task restarts and
  // config writes) or on the task's next tick.
  s_externallyTriggered.store(true);

  OpenShock::ScopedLock lock__(&s_estopMutex);

  if (s_estopTask.running()) {
    return;  // Picked up by the manager task on its next tick
  }

  OS_LOGW(TAG, "Software EStop triggered without an EStop input configured, latching until reboot");
  estopmgr_latchWithoutTask();
}
