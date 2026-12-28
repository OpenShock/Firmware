#include <freertos/FreeRTOS.h>

#include "estop/EStopManager.h"

const char* const TAG = "EStopManager";

#include "BoardDescriptor.h"
#include "Chipset.h"
#include "estop/EStopConfig.h"
#include "estop/EStopStateMachine.h"
#include "events/Events.h"
#include "Logging.h"
#include "PinOwnership.h"
#include "SimpleMutex.h"
#include "Temporal.h"
#include "util/ManagedTask.h"

#include <driver/gpio.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <freertos/timers.h>

#include <atomic>
#include <cstdint>

using namespace OpenShock;

static OpenShock::SimpleMutex s_estopMutex = {};
// Guarded via Mutex
static ManagedTask s_estopTask(TAG, "EStop task");
static gpio_num_t s_estopPin = GPIO_NUM_NC;  // Captured by value when the task starts
static bool s_estopLatching  = false;        // Captured by value when the task starts

// Wrapped in atomics as they're read (or set via public methods) by Tasks potentially running on other cores.
static std::atomic<int64_t> s_estopActivatedAt = 0;  // When == 0, EStop not active. When != 0, EStop is active.
// Mirrors `s_estopActivatedAt != 0` for IsEStopped(), which runs on every command and every RF frame:
// std::atomic<int64_t> isn't lock-free on these chips (every access takes a global spinlock), a bool is.
// Set no later than the timestamp and cleared after it, so IsEStopped() never reports clear while it is set.
static std::atomic<bool> s_estopActive = false;
// See EStopManager::ActivationCount(). Bumped after s_estopActive is set and before it can clear again: whoever reads the
// new count either sees the E-Stop active, or knows that it has cleared since.
static std::atomic<uint32_t> s_estopActivations = 0;
// A software trigger not yet taken over by the task. IsEStopped() reports it at once, so the trigger needs no lock
// and doesn't wait for the next tick.
static std::atomic<bool> s_externallyTriggered = false;

static bool s_estopInitialized = false;

// The last state listeners were told about. Outlives the task, so an event that could not be posted is retried by the
// next one. Owned by the manager task while it runs, guarded by s_estopMutex otherwise.
static EStopState s_publishedState = EStopState::Idle;
static bool s_publishFailing       = false;  // Logs a run of failed posts once, not on every sample

// Without a timeout this never blocks. Call it again to retry; it does nothing once the state is published.
static void estopmgr_publishState(EStopState state, TickType_t timeout = 0)
{
  if (state == s_publishedState) {
    return;  // No state change -> no event
  }

  // Post the current state as the event payload
  esp_err_t err = esp_event_post(OPENSHOCK_EVENTS, OPENSHOCK_EVENT_ESTOP_STATE_CHANGED, &state, sizeof(state), timeout);

  if (err == ESP_OK) {
    s_publishedState = state;
    s_publishFailing = false;
  } else if (!s_publishFailing) {
    s_publishFailing = true;
    OS_LOGE(TAG, "Failed to publish EStop event, will retry: %s", esp_err_to_name(err));
  }
}

static void estopmgr_setActive()
{
  if (!s_estopActive.exchange(true)) {
    s_estopActivations.fetch_add(1);
  }
}

static void estopmgr_latchWithoutTask();

// Samples the estop at a fixed rate and updates internal state + events
static void estopmgr_managerTask(gpio_num_t estopPin, bool latching)
{
  EStopStateMachine machine(latching);

  // Carry over an E-Stop latched while no task was running (software trigger); it must be cleared with the button.
  int64_t latchedAt = s_estopActivatedAt.load(std::memory_order_relaxed);
  if (latchedAt != 0) {
    machine.Trigger(latchedAt);
  }

  // On the task watchdog for as long as it samples: a wedged sampler means the kill switch silently stops working.
  // Fed every 5 ms sample, so only a real hang (not a slow log) can trip it.
  TaskUtils::TaskWatchdog watchdog;

  // Check if killing manager was requested, continue looping otherwise
  TickType_t lastWake = xTaskGetTickCount();
  while (!s_estopTask.stopRequested()) {
    watchdog.feed();
    // Fixed rate: the debounce and hold timings (EStopStateMachine) assume samples this far apart, whatever the loop
    // body costs
    if (xTaskDelayUntil(&lastWake, pdMS_TO_TICKS(CONFIG_OPENSHOCK_ESTOP_POLL_INTERVAL_MS)) == pdFALSE) {
      // Running late, e.g. after a flash write. Catching up would take the missed samples back to back, and a debounce
      // full of those spans no time at all, so carry on from here instead.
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
    if (machine.activatedAt() != 0) {
      estopmgr_setActive();
      s_estopActivatedAt.store(machine.activatedAt());
    } else {
      s_estopActivatedAt.store(0);
      s_estopActive.store(false);
    }

    // Cleared only once the activation is mirrored, so IsEStopped() never sees neither
    if (triggered) {
      s_externallyTriggered.store(false);
    }

    // Never waits: a full event queue must not hold up sampling. Tried again on the next sample.
    estopmgr_publishState(machine.state());
  }

  // An active E-Stop survives the stop: s_estopActivatedAt stays set, and the next task takes it over (or, with no
  // task, it stays latched until reboot). Clearing it here would release it without the hold-to-clear.
  if (machine.activatedAt() != 0) {
    return;
  }

  // Nothing left to sample, so this may wait
  estopmgr_publishState(EStopState::Idle, pdMS_TO_TICKS(750));
}

// Validates and configures `pin` as an EStop input. Does not touch s_estopPin
// or any other pin; caller owns the s_estopPin assignment and old-pin release.
static bool estopmgr_configurePin(gpio_num_t pin)
{
  if (!OpenShock::IsValidInputPin(pin)) {
    OS_LOGE(TAG, "Invalid EStop pin: %hhi", static_cast<int8_t>(pin));
    return false;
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

// Requires PinOwnership::Lock().
static void estopmgr_releasePin(gpio_num_t pin)
{
  // An imported config can put the E-Stop on an LED pin; leave that pin to the LED
  if (pin == GPIO_NUM_NC || PinOwnership::IsReservedForEStop(pin)) {
    return;
  }

  esp_err_t err = gpio_reset_pin(pin);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to reset old EStop pin: %s", esp_err_to_name(err));
  }
}

// The input relies on the internal pull-up. Input-only pins (ESP32 GPIO34-39) have none, and gpio_config only logs that.
static bool estopmgr_hasPullUp(gpio_num_t pin)
{
  return GPIO_IS_VALID_OUTPUT_GPIO(pin);
}

// Requires s_estopMutex, and s_estopPin to be set and configured.
static bool estopmgr_taskStart()
{
  if (s_estopTask.running()) {
    OS_LOGW(TAG, "Tried to enable EStop manager, but was already running");
    return true;
  }

  // The pin and switch type are captured by value, so the task keeps running with what it was started with even if the
  // globals change.
  gpio_num_t pin = s_estopPin;
  bool latching  = s_estopLatching;
  if (!s_estopTask.start(TAG, CONFIG_OPENSHOCK_ESTOP_TASK_STACK_SIZE, CONFIG_OPENSHOCK_ESTOP_TASK_PRIORITY, 1, [pin, latching] { estopmgr_managerTask(pin, latching); })) {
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
}

bool EStopManager::Init()
{
  if (s_estopInitialized) {
    return true;
  }
  s_estopInitialized = true;

  const Config::EStopConfig cfg = OpenShock::Config::GetEStopConfig();

  OpenShock::ScopedLock pinLock(&PinOwnership::Lock());
  OpenShock::ScopedLock lock__(&s_estopMutex);

  // Set regardless of enabled, so a later SetEStopEnabled(true) starts the task with the right switch type.
  s_estopLatching = cfg.latching;

  if (!cfg.enabled) {
    return true;
  }

  // Only logged: failing setup would leave a hub with an imported bad pin restarting forever, and an input-only pin may
  // well have an external pull-up. RF stays off a pin the E-Stop is configured on (CommandHandler::Init).
  if (PinOwnership::IsReservedForEStop(cfg.gpioPin)) {
    OS_LOGE(TAG, "EStop pin %hhi is also the RF TX or an LED pin", static_cast<int8_t>(cfg.gpioPin));
  }
  if (!estopmgr_hasPullUp(cfg.gpioPin)) {
    OS_LOGW(TAG, "EStop pin %hhi has no internal pull-up and needs an external one", static_cast<int8_t>(cfg.gpioPin));
  }

  if (!estopmgr_configurePin(cfg.gpioPin)) {
    return false;
  }

  s_estopPin = cfg.gpioPin;

  return estopmgr_taskStart();
}

// Requires s_estopMutex. Puts the task back after a change that didn't work out, on the pin and switch type it had.
static void estopmgr_restoreTask()
{
  if (!estopmgr_taskStart()) {
    // Task is gone and we can't bring it back, so no pin is sampled. Fail safe: latch until reboot, which restarts the
    // task from the config.
    OS_LOGE(TAG, "Failed to restart EStop task, latching EStop until reboot");
    estopmgr_latchWithoutTask();
  }
}

// Every setter saves first and only then touches the running E-Stop: a failed save changes nothing, so the kill switch
// can't be off (or on another pin) while the caller is told that it failed.

static bool estopmgr_enable()
{
  if (s_estopTask.running()) {
    return Config::SetEStopEnabled(true);  // Saved even so: an earlier save may have failed
  }

  if (s_estopPin == GPIO_NUM_NC) {
    gpio_num_t pin = Config::GetEStopGpioPin();
    if (pin == GPIO_NUM_NC) {
      OS_LOGW(TAG, "No valid pin is defined, refusing to enable EStop");
      return false;
    }
    if (PinOwnership::IsReservedForEStop(pin)) {
      OS_LOGE(TAG, "EStop pin %hhi is also the RF TX or an LED pin, refusing to enable EStop", static_cast<int8_t>(pin));
      return false;
    }
    if (!estopmgr_configurePin(pin)) {
      return false;
    }
    s_estopPin = pin;
  }

  const bool wasEnabled = Config::GetEStopEnabled();
  if (!Config::SetEStopEnabled(true)) {
    OS_LOGE(TAG, "Failed to save EStop enabled state to config");
    return false;
  }

  if (!estopmgr_taskStart()) {
    if (!Config::SetEStopEnabled(wasEnabled)) {
      OS_LOGE(TAG, "Failed to restore EStop enabled state in config");
    }
    return false;
  }

  return true;
}

static bool estopmgr_disable()
{
  // Without its task an active EStop could no longer be cleared.
  if (EStopManager::IsEStopped()) {
    OS_LOGW(TAG, "Refusing to disable EStop while it is active");
    return false;
  }

  const bool wasEnabled = Config::GetEStopEnabled();
  if (!Config::SetEStopEnabled(false)) {
    OS_LOGE(TAG, "Failed to save EStop enabled state to config");
    return false;
  }

  if (!s_estopTask.running()) {
    return true;
  }
  estopmgr_taskStop();

  // A press or software trigger can activate the E-Stop while the task stops
  if (EStopManager::IsEStopped()) {
    OS_LOGW(TAG, "EStop activated while disabling it, keeping it enabled");
    estopmgr_restoreTask();
    if (!Config::SetEStopEnabled(wasEnabled)) {
      OS_LOGE(TAG, "Failed to restore EStop enabled state in config");
    }
    return false;
  }

  return true;
}

bool EStopManager::SetEStopEnabled(bool enabled)
{
  OpenShock::ScopedLock pinLock(&PinOwnership::Lock());
  OpenShock::ScopedLock lock__(&s_estopMutex);

  return enabled ? estopmgr_enable() : estopmgr_disable();
}

bool EStopManager::SetEStopPin(gpio_num_t pin)
{
  // Held from the check to the save, so SetRfTxPin can't claim the pin in between
  OpenShock::ScopedLock pinLock(&PinOwnership::Lock());
  OpenShock::ScopedLock lock__(&s_estopMutex);

  if (s_estopPin == pin && pin != GPIO_NUM_NC) {
    return Config::SetEStopGpioPin(pin);  // Saved even so: an earlier save may have failed
  }

  if (!OpenShock::IsValidInputPin(pin)) {
    OS_LOGE(TAG, "Invalid EStop pin: %hhi", static_cast<int8_t>(pin));
    return false;
  }

  if (PinOwnership::IsReservedForEStop(pin)) {
    OS_LOGE(TAG, "Refusing EStop pin %hhi, it is the RF TX or an LED pin", static_cast<int8_t>(pin));
    return false;
  }

  if (!estopmgr_hasPullUp(pin) && pin != Board::Get().estopGpio) {
    OS_LOGE(TAG, "Refusing EStop pin %hhi, it has no internal pull-up", static_cast<int8_t>(pin));
    return false;
  }

  const auto activations = ActivationCount();
  if (s_externallyTriggered.load() || s_estopActive.load()) {
    OS_LOGW(TAG, "Refusing to change EStop pin while EStop is active");
    return false;
  }

  // Configure and save the new pin before touching anything else. If either fails the running task keeps sampling the
  // old pin and the manager stays healthy.
  if (!estopmgr_configurePin(pin)) {
    return false;
  }

  const auto oldConfig = Config::GetEStopConfig();
  if (!Config::SetEStopGpioPin(pin)) {
    OS_LOGE(TAG, "Failed to save EStop pin to config");
    estopmgr_releasePin(pin);
    return false;
  }

  const gpio_num_t oldPin = s_estopPin;
  const bool wasRunning   = s_estopTask.running();

  // The old input can trip during persistence or the last sample. Keep
  // monitoring it until cleared.
  estopmgr_taskStop();
  const auto rollback = [&] {
    s_estopPin = oldPin;
    if (wasRunning) {
      estopmgr_restoreTask();
    }
    estopmgr_releasePin(pin);
    // The original configuration may have had no pin at all.
    if (!Config::SetEStopConfig(oldConfig)) {
      OS_LOGE(TAG, "Failed to restore EStop pin in config");
    }
    return false;
  };
  if (activations != ActivationCount() || s_externallyTriggered.load() || s_estopActive.load()) {
    return rollback();
  }
  s_estopPin = pin;
  if (wasRunning && !estopmgr_taskStart()) {
    return rollback();
  }

  estopmgr_releasePin(oldPin);

  return true;
}

// Requires s_estopMutex. Restarts the task with the new switch type.
static bool estopmgr_applyLatching(bool latching)
{
  const bool oldLatching = s_estopLatching;

  if (!s_estopTask.running()) {
    s_estopLatching = latching;
    return true;
  }

  // The task captures the switch type when it starts, so restart it to apply the new one.
  estopmgr_taskStop();

  // A press or software trigger can activate the E-Stop while the task stops; keep the old switch type then.
  if (EStopManager::IsEStopped()) {
    OS_LOGW(TAG, "EStop activated while changing the switch type, keeping the old one");
    estopmgr_restoreTask();
    return false;
  }

  s_estopLatching = latching;
  if (!estopmgr_taskStart()) {
    s_estopLatching = oldLatching;
    estopmgr_restoreTask();
    return false;
  }

  return true;
}

bool EStopManager::SetEStopLatching(bool latching)
{
  OpenShock::ScopedLock lock__(&s_estopMutex);

  // An active E-Stop carried into the other switch type could be cleared without the way its own type clears it.
  if (s_estopLatching != latching && EStopManager::IsEStopped()) {
    OS_LOGW(TAG, "Refusing to change EStop switch type while EStop is active");
    return false;
  }

  // Saved even when the running switch type already matches: an earlier save may have failed
  const bool oldSaved = Config::GetEStopLatching();
  if (!Config::SetEStopLatching(latching)) {
    OS_LOGE(TAG, "Failed to save EStop switch type to config");
    return false;
  }

  if (s_estopLatching != latching && !estopmgr_applyLatching(latching)) {
    if (!Config::SetEStopLatching(oldSaved)) {
      OS_LOGE(TAG, "Failed to restore EStop switch type in config");
    }
    return false;
  }

  return true;
}

bool EStopManager::IsEStopped()
{
  // The trigger first: the task clears it only after setting s_estopActive, so the other order could miss both
  return s_externallyTriggered.load() || s_estopActive.load();
}

uint32_t EStopManager::ActivationCount()
{
  return s_estopActivations.load();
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
  // Active either way: just latched, or already was
  estopmgr_setActive();
  int64_t expected = 0;
  s_estopActivatedAt.compare_exchange_strong(expected, OpenShock::millis());
  s_externallyTriggered.store(false);  // Taken over by the latch

  // Bounded: the latch itself is already in effect, the event only informs listeners. If it fails, the next trigger or
  // the next task retries it.
  estopmgr_publishState(EStopState::Active, pdMS_TO_TICKS(750));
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
