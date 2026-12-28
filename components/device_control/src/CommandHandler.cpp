#include <freertos/FreeRTOS.h>

#include "CommandHandler.h"

const char* const TAG = "CommandHandler";

#include "BoardDescriptor.h"
#include "Chipset.h"
#include "estop/EStopConfig.h"
#include "estop/EStopManager.h"
#include "events/Events.h"
#include "Logging.h"
#include "PinOwnership.h"
#include "radio/RFConfig.h"
#include "radio/rmt/PulseTiming.h"

#include "OpenShock.h"
#include "radio/RFTransmitter.h"
#include "SimpleMutex.h"
#include "Temporal.h"
#include "util/ManagedTask.h"
#include <cstring>

#include <freertos/queue.h>
#include <freertos/task.h>

#include <algorithm>
#include <memory>
#include <unordered_map>

// WiFiManager keeps the radio out of power save for its idle period (at least 5 minutes) after the last command, so a
// session only needs refreshing now and then, not a broadcast per command.
const int64_t ACTIVITY_POST_INTERVAL = OPENSHOCK_EVENT_DEVICE_ACTIVITY_INTERVAL_MS;

static uint32_t calculateEepyTime(int64_t timeToKeepAlive)
{
  int64_t now = OpenShock::millis();
  return static_cast<uint32_t>(std::clamp<int64_t>(timeToKeepAlive - now, 0, CONFIG_OPENSHOCK_KEEPALIVE_INTERVAL_MS));
}

struct KnownShocker {
  bool killTask;
  OpenShock::ShockerModelType model;
  uint16_t shockerId;
  int64_t lastActivityTimestamp;
  uint32_t estopCount;  // EStopManager::ActivationCount() when the command was issued
};

// Creating and replacing the transmitter (Init, SetRfTxPin from httpd or serial) is serialized by PinOwnership::Lock(),
// which the command path never takes. Lock order: PinOwnership::Lock() before s_rfTransmitterMutex.

// Guards only the pointer; held for a copy or a swap, never across the transmitter's destructor.
static OpenShock::SimpleMutex s_rfTransmitterMutex               = {};
static std::shared_ptr<OpenShock::RFTransmitter> s_rfTransmitter = nullptr;

static std::shared_ptr<OpenShock::RFTransmitter> GetTransmitter()
{
  OpenShock::ScopedLock lock__(&s_rfTransmitterMutex);
  return s_rfTransmitter;
}

static bool TryCreateTransmitter(gpio_num_t txPin, bool persist = false)
{
  auto transmitter = std::make_shared<OpenShock::RFTransmitter>(txPin);
  if (!transmitter->ok()) {
    return false;
  }

  // Do not expose the new pin to senders until the settings write succeeds.
  if (persist && !OpenShock::Config::SetRFConfigTxPin(txPin)) {
    OS_LOGE(TAG, "Failed to save RF TX pin");
    return false;
  }

  OpenShock::ScopedLock lock__(&s_rfTransmitterMutex);
  s_rfTransmitter = std::move(transmitter);
  return true;
}

// Requires PinOwnership::Lock(). Unpublishes the transmitter and destroys it on the calling task, so its RMT channel is
// free before a new one is created and its destructor (a task join and RMT teardown) never runs under
// s_rfTransmitterMutex or on a command sender that happened to hold the last copy.
static bool DestroyTransmitter()
{
  std::shared_ptr<OpenShock::RFTransmitter> old;
  {
    OpenShock::ScopedLock lock__(&s_rfTransmitterMutex);
    old = std::move(s_rfTransmitter);
  }
  if (old == nullptr) {
    return true;
  }

  // Command senders hold a copy only across SendCommand (bounded by its 10 ms queue wait)
  for (int i = 0; i < 50 && old.use_count() > 1; ++i) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  if (old.use_count() > 1) {
    OS_LOGW(TAG, "RF transmitter still in use, keeping its pin");
    OpenShock::ScopedLock lock(&s_rfTransmitterMutex);
    s_rfTransmitter = std::move(old);
    return false;
  }
  return true;
}

static OpenShock::SimpleMutex s_keepAliveMutex = {};
static QueueHandle_t s_keepAliveQueue          = nullptr;
static OpenShock::ManagedTask s_keepAliveTask(TAG, "Keep-alive task");

using namespace OpenShock;

static void commandhandler_keepalivetask()
{
  int64_t timeToKeepAlive = CONFIG_OPENSHOCK_KEEPALIVE_INTERVAL_MS;

  // Map of (model, shocker ID) to its last activity; IDs are only unique per model
  std::unordered_map<uint32_t, KnownShocker> activityMap;

  while (true) {
    // Calculate eepyTime based on the timeToKeepAlive
    uint32_t eepyTime = calculateEepyTime(timeToKeepAlive);

    KnownShocker cmd;
    while (xQueueReceive(s_keepAliveQueue, &cmd, pdMS_TO_TICKS(eepyTime)) == pdTRUE) {
      if (cmd.killTask) {
        OS_LOGI(TAG, "Received kill command, exiting keep-alive task");
        return;
      }

      uint32_t key = (static_cast<uint32_t>(cmd.model) << 16) | cmd.shockerId;
      if (activityMap.size() >= CONFIG_OPENSHOCK_KEEPALIVE_MAX_SHOCKERS && !activityMap.contains(key)) {
        auto oldest = std::ranges::min_element(activityMap, {}, [](const auto& entry) { return entry.second.lastActivityTimestamp; });
        OS_LOGW(TAG, "Keeping more than %d shockers alive, dropping shocker %u", CONFIG_OPENSHOCK_KEEPALIVE_MAX_SHOCKERS, oldest->second.shockerId);
        activityMap.erase(oldest);
      }
      activityMap[key] = cmd;

      eepyTime = calculateEepyTime(std::min(timeToKeepAlive, cmd.lastActivityTimestamp + CONFIG_OPENSHOCK_KEEPALIVE_INTERVAL_MS));
    }

    // Update the time to now
    int64_t now = OpenShock::millis();

    const uint32_t estopCount = EStopManager::ActivationCount();  // Before IsEStopped(), see ActivationCount()

    // The task stays up through an E-Stop (stopping it from the event loop would join a task there) and simply sends
    // nothing. Shockers seen before the E-Stop are forgotten; only commands accepted after it count again.
    if (EStopManager::IsEStopped()) {
      activityMap.clear();
      timeToKeepAlive = now + CONFIG_OPENSHOCK_KEEPALIVE_INTERVAL_MS;
      continue;
    }
    std::erase_if(activityMap, [estopCount](const auto& entry) { return entry.second.estopCount != estopCount; });

    // Keep track of the minimum activity time, so we know when to wake up
    timeToKeepAlive = now + CONFIG_OPENSHOCK_KEEPALIVE_INTERVAL_MS;

    // For every entry that has a keep-alive time less than now, send a keep-alive
    for (auto it = activityMap.begin(); it != activityMap.end(); ++it) {
      auto& cmdRef = it->second;

      if (cmdRef.lastActivityTimestamp + CONFIG_OPENSHOCK_KEEPALIVE_INTERVAL_MS < now) {
        OS_LOGV(TAG, "Sending keep-alive for shocker %u", cmdRef.shockerId);

        auto transmitter = GetTransmitter();
        if (transmitter == nullptr) {
          OS_LOGW(TAG, "RF Transmitter is not initialized, ignoring keep-alive");
          break;
        }

        if (!transmitter->SendCommand(cmdRef.model, cmdRef.shockerId, ShockerCommandType::Vibrate, 0, CONFIG_OPENSHOCK_KEEPALIVE_DURATION_MS, false, estopCount)) {
          OS_LOGW(TAG, "Failed to send keep-alive for shocker %u", cmdRef.shockerId);
        }

        cmdRef.lastActivityTimestamp = now;
      }

      timeToKeepAlive = std::min(timeToKeepAlive, cmdRef.lastActivityTimestamp + CONFIG_OPENSHOCK_KEEPALIVE_INTERVAL_MS);
    }
  }
}

// Requires s_keepAliveMutex. Lets WiFiManager keep the radio awake while commands are coming in, at most once per
// ACTIVITY_POST_INTERVAL. Never waits: when the event queue is full the next command reports the activity instead.
static void reportActivity()
{
  static int64_t lastPost = 0;
  static bool posted      = false;

  int64_t now = OpenShock::millis();
  if (posted && now - lastPost < ACTIVITY_POST_INTERVAL) {
    return;
  }
  if (esp_event_post(OPENSHOCK_EVENTS, OPENSHOCK_EVENT_DEVICE_ACTIVITY, nullptr, 0, 0) == ESP_OK) {
    lastPost = now;
    posted   = true;
  }
}

static bool internalSetKeepAliveEnabled(bool enabled)
{
  // Called from Init and from serial/portal tasks; the check must be under the lock.
  ScopedLock lock__(&s_keepAliveMutex);

  bool wasEnabled = s_keepAliveQueue != nullptr && s_keepAliveTask.running();

  if (enabled == wasEnabled) {
    return true;
  }

  if (enabled) {
    OS_LOGV(TAG, "Enabling keep-alive task");

    s_keepAliveQueue = xQueueCreate(CONFIG_OPENSHOCK_KEEPALIVE_QUEUE_SIZE, sizeof(KnownShocker));
    if (s_keepAliveQueue == nullptr) {
      OS_LOGE(TAG, "Failed to create keep-alive task");
      return false;
    }

    if (!s_keepAliveTask.startExpensive("KeepAliveTask", CONFIG_OPENSHOCK_KEEPALIVE_TASK_STACK_SIZE, CONFIG_OPENSHOCK_KEEPALIVE_TASK_PRIORITY, commandhandler_keepalivetask)) {
      OS_LOGE(TAG, "Failed to create keep-alive task");

      vQueueDelete(s_keepAliveQueue);
      s_keepAliveQueue = nullptr;

      return false;
    }
  } else {
    OS_LOGV(TAG, "Disabling keep-alive task");
    if (s_keepAliveTask.running() && s_keepAliveQueue != nullptr) {
      // The task blocks on its queue, so wake it with a kill command. Drop pending activity first so it always fits.
      s_keepAliveTask.stop([] {
        xQueueReset(s_keepAliveQueue);

        KnownShocker cmd;
        memset(&cmd, 0, sizeof(cmd));
        cmd.killTask = true;
        if (xQueueSend(s_keepAliveQueue, &cmd, pdMS_TO_TICKS(100)) != pdTRUE) {
          OS_LOGE(TAG, "Failed to queue keep-alive kill command");
        }
      });
      vQueueDelete(s_keepAliveQueue);
      s_keepAliveQueue = nullptr;
    } else {
      OS_LOGW(TAG, "keep-alive task is already disabled? Something might be wrong.");
    }
  }

  return true;
}

static bool s_initialized = false;

bool CommandHandler::Init()
{
  ScopedLock pinLock(&PinOwnership::Lock());
  if (s_initialized) {
    OS_LOGW(TAG, "RF Transmitter and EStopManager are already initialized?");
    return true;
  }
  s_initialized = true;

  const Config::RFConfig rfConfig = Config::GetRFConfig();
  Rmt::SetSkewUs(rfConfig.skewUs);

  // Runs through E-Stops too; the task itself sends nothing while e-stopped
  if (rfConfig.keepAliveEnabled) {
    internalSetKeepAliveEnabled(true);
  }

  const auto pins   = PinOwnership::ReadLocked();
  gpio_num_t txPin  = rfConfig.txPin;
  const auto status = pins.Check(PinOwnership::Role::RfTx, txPin);
  if (status != PinOwnership::Status::Invalid && status != PinOwnership::Status::Available) {
    // Kept in config rather than replaced: the board's default may not be where the transmitter is wired, and commands
    // would then report success while nothing goes out. Ok() is false until a free pin is set.
    OS_LOGE(TAG, "Configured RF TX pin (%hhi) is also the E-Stop or an LED pin, RF stays off until a free pin is set", txPin);
    return true;
  }

  // Without a usable pin, or a config that can be saved, RF stays off but setup goes on: failing it would restart the hub
  // forever, before anyone gets to fix the pin through the portal or the serial console.
  if (status == PinOwnership::Status::Invalid) {
    const int8_t boardTxPin = Board::Get().rfTxGpio;
    if (pins.Check(PinOwnership::Role::RfTx, static_cast<gpio_num_t>(boardTxPin)) != PinOwnership::Status::Available) {
      OS_LOGE(TAG, "Configured RF TX pin (%hhi) is invalid, and default pin (%hhi) is invalid or in use, RF stays off until a pin is set", txPin, boardTxPin);

      // So the unusable pin no longer counts as taken by RF (PinOwnership)
      const auto noPin = static_cast<gpio_num_t>(OPENSHOCK_GPIO_INVALID);
      if (txPin != noPin && !Config::SetRFConfigTxPin(noPin)) {
        OS_LOGE(TAG, "Failed to clear RF TX pin in config");
      }
      return true;
    }

    OS_LOGW(TAG, "Configured RF TX pin (%hhi) is invalid, using default pin (%hhi)", txPin, boardTxPin);
    txPin = static_cast<gpio_num_t>(boardTxPin);
    if (!Config::SetRFConfigTxPin(txPin)) {
      OS_LOGE(TAG, "Failed to save the default RF TX pin, RF stays off until a pin is set");
      return true;
    }
  }

  if (!TryCreateTransmitter(txPin)) {
    OS_LOGE(TAG, "Failed to initialize RF Transmitter");
    return false;
  }

  return true;
}

int CommandHandler::GetRfSkewUs()
{
  return Rmt::GetSkewUs();
}

bool CommandHandler::SetRfSkewUs(int skewUs)
{
  // Serialize portal and console writes so their live and persisted values cannot diverge.
  static SimpleMutex mutex;
  ScopedLock lock(&mutex);
  return Config::SetRFConfigSkewUs(skewUs) && Rmt::SetSkewUs(skewUs);
}

bool CommandHandler::Ok()
{
  auto transmitter = GetTransmitter();
  return transmitter != nullptr && transmitter->ok();
}

SetGPIOResultCode CommandHandler::SetRfTxPin(gpio_num_t txPin)
{
  ScopedLock pinLock(&PinOwnership::Lock());
  const auto pins   = PinOwnership::ReadLocked();
  const auto status = pins.Check(PinOwnership::Role::RfTx, txPin);
  if (status == PinOwnership::Status::Invalid) {
    return SetGPIOResultCode::InvalidPin;
  }
  if (status != PinOwnership::Status::Available) {
    return SetGPIOResultCode::PinInUse;
  }

  const gpio_num_t oldPin = GetLiveRfTxPin();
  if (oldPin != txPin || !Ok()) {  // Setting the same pin again rebuilds a broken transmitter
    // Free the old RMT channel first: two live channels can exhaust TX channels on smaller chips.
    if (!DestroyTransmitter()) {
      return SetGPIOResultCode::InternalError;
    }

    OS_LOGV(TAG, "Creating new RF transmitter");
    if (!TryCreateTransmitter(txPin, true)) {
      OS_LOGE(TAG, "Failed to initialize RF transmitter");

      // Keep RF working on the previous pin rather than leaving it down
      if (pins.Check(PinOwnership::Role::RfTx, oldPin) == PinOwnership::Status::Available && !TryCreateTransmitter(oldPin)) {
        OS_LOGE(TAG, "Failed to restore RF transmitter on previous pin %hhi", oldPin);
      }

      return SetGPIOResultCode::InternalError;
    }
  } else if (!Config::SetRFConfigTxPin(txPin)) {
    OS_LOGE(TAG, "Failed to set RF TX pin in config");
    return SetGPIOResultCode::InternalError;
  }

  return SetGPIOResultCode::Success;
}

bool CommandHandler::SetKeepAliveEnabled(bool enabled)
{
  // Saved first, so a failed save leaves the running task as it was
  const bool wasEnabled = Config::GetRFConfigKeepAliveEnabled();
  if (!Config::SetRFConfigKeepAliveEnabled(enabled)) {
    OS_LOGE(TAG, "Failed to set keep-alive enabled in config");
    return false;
  }

  if (!internalSetKeepAliveEnabled(enabled)) {
    if (!Config::SetRFConfigKeepAliveEnabled(wasEnabled)) {
      OS_LOGE(TAG, "Failed to restore keep-alive enabled in config");
    }
    return false;
  }

  return true;
}

gpio_num_t CommandHandler::GetLiveRfTxPin()
{
  auto transmitter = GetTransmitter();
  return transmitter ? transmitter->GetTxPin() : GPIO_NUM_NC;
}

gpio_num_t CommandHandler::GetRfTxPin()
{
  const auto pin = GetLiveRfTxPin();
  return pin == GPIO_NUM_NC ? Config::GetRFConfigTxPin() : pin;
}

bool CommandHandler::HandleCommand(ShockerModelType model, uint16_t shockerId, ShockerCommandType type, uint8_t intensity, uint16_t durationMs)
{
  return HandleCommand(model, shockerId, type, intensity, durationMs, EStopManager::ActivationCount());
}

bool CommandHandler::HandleCommand(ShockerModelType model, uint16_t shockerId, ShockerCommandType type, uint8_t intensity, uint16_t durationMs, uint32_t estopCount)
{
  if (estopCount != EStopManager::ActivationCount() || EStopManager::IsEStopped()) {
    OS_LOGD(TAG, "Ignoring shocker command due to EmergencyStop being activated");
    return false;
  }

  auto transmitter = GetTransmitter();
  if (transmitter == nullptr) {
    OS_LOGW(TAG, "RF Transmitter is not initialized, ignoring command");
    return false;
  }

  bool ok = transmitter->SendCommand(model, shockerId, type, intensity, durationMs, true, estopCount);

  ScopedLock lock__ka(&s_keepAliveMutex);

  if (ok) {
    reportActivity();
  }

  if (ok && model != ShockerModelType::Petrainer998DR && s_keepAliveQueue != nullptr) {
    KnownShocker cmd {.killTask = false, .model = model, .shockerId = shockerId, .lastActivityTimestamp = OpenShock::millis() + durationMs, .estopCount = estopCount};
    // Never waits: one message can carry hundreds of commands, and a missed entry only costs a keep-alive
    if (xQueueSend(s_keepAliveQueue, &cmd, 0) != pdTRUE) {
      OS_LOGW(TAG, "Keep-alive queue is full, not tracking shocker %u", shockerId);
    }
  }

  return ok;
}
