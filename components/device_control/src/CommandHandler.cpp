#include <freertos/FreeRTOS.h>

#include "CommandHandler.h"

const char* const TAG = "CommandHandler";

#include "BoardDescriptor.h"
#include "Chipset.h"
#include "estop/EStopConfig.h"
#include "estop/EStopManager.h"
#include "Logging.h"
#include "radio/RFConfig.h"

#include "OpenShock.h"
#include "PinOwnership.h"  // Private, next to this file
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
};

// Creating and replacing the transmitter (Init, SetRfTxPin from httpd or serial) is serialized by PinOwnership::g_mutex,
// which the command path never takes. Lock order: PinOwnership::g_mutex before s_rfTransmitterMutex.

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

  // Before command senders see the new pin, so a failed save leaves live and saved pin the same
  if (persist && !OpenShock::Config::SetRFConfigTxPin(txPin)) {
    OS_LOGE(TAG, "Failed to set RF TX pin in config");
    return false;
  }

  OpenShock::ScopedLock lock__(&s_rfTransmitterMutex);
  s_rfTransmitter = std::move(transmitter);
  return true;
}
// Requires PinOwnership::g_mutex. Unpublishes the transmitter and destroys it on the calling task, so its RMT channel is
// free before a new one is created and its destructor (a task join and RMT teardown) never runs under
// s_rfTransmitterMutex or on a command sender that happened to hold the last copy.
static void DestroyTransmitter()
{
  std::shared_ptr<OpenShock::RFTransmitter> old;
  {
    OpenShock::ScopedLock lock__(&s_rfTransmitterMutex);
    old = std::move(s_rfTransmitter);
  }
  if (old == nullptr) {
    return;
  }

  // Command senders hold a copy only across SendCommand (bounded by its 10 ms queue wait)
  for (int i = 0; i < 50 && old.use_count() > 1; ++i) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  if (old.use_count() > 1) {
    OS_LOGW(TAG, "RF transmitter still in use, it will be destroyed by its last user");
  }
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
        auto oldest = std::min_element(activityMap.begin(), activityMap.end(), [](const auto& a, const auto& b) { return a.second.lastActivityTimestamp < b.second.lastActivityTimestamp; });
        OS_LOGW(TAG, "Keeping more than %d shockers alive, dropping shocker %u", CONFIG_OPENSHOCK_KEEPALIVE_MAX_SHOCKERS, oldest->second.shockerId);
        activityMap.erase(oldest);
      }
      activityMap[key] = cmd;

      eepyTime = calculateEepyTime(std::min(timeToKeepAlive, cmd.lastActivityTimestamp + CONFIG_OPENSHOCK_KEEPALIVE_INTERVAL_MS));
    }

    // Update the time to now
    int64_t now = OpenShock::millis();

    // The task stays up through an E-Stop (stopping it from the event loop would join a task there) and simply sends
    // nothing. Shockers seen before the E-Stop are forgotten; only commands accepted after it count again.
    if (EStopManager::IsEStopped()) {
      activityMap.clear();
      timeToKeepAlive = now + CONFIG_OPENSHOCK_KEEPALIVE_INTERVAL_MS;
      continue;
    }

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

        if (!transmitter->SendCommand(cmdRef.model, cmdRef.shockerId, ShockerCommandType::Vibrate, 0, CONFIG_OPENSHOCK_KEEPALIVE_DURATION_MS, false)) {
          OS_LOGW(TAG, "Failed to send keep-alive for shocker %u", cmdRef.shockerId);
        }

        cmdRef.lastActivityTimestamp = now;
      }

      timeToKeepAlive = std::min(timeToKeepAlive, cmdRef.lastActivityTimestamp + CONFIG_OPENSHOCK_KEEPALIVE_INTERVAL_MS);
    }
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

// Whether the E-Stop samples this pin, going by config: EStopManager starts before CommandHandler::Init().
static bool EStopSamples(gpio_num_t pin)
{
  const Config::EStopConfig estop = Config::GetEStopConfig();
  return estop.enabled && pin != GPIO_NUM_NC && pin == estop.gpioPin;
}

bool CommandHandler::Init()
{
  static bool initialized = false;
  if (initialized) {
    OS_LOGW(TAG, "RF Transmitter and EStopManager are already initialized?");
    return true;
  }
  initialized = true;

  const Config::RFConfig rfConfig = Config::GetRFConfig();

  // Runs through E-Stops too; the task itself sends nothing while e-stopped
  if (rfConfig.keepAliveEnabled) {
    internalSetKeepAliveEnabled(true);
  }

  ScopedLock pinLock(&PinOwnership::g_mutex);

  gpio_num_t txPin = rfConfig.txPin;

  // Driving the E-Stop input would defeat the kill switch, so the E-Stop keeps a pin both are configured on. The saved RF
  // pin stays as it is then: only the user can tell which of the two is wrong.
  const bool invalid = !OpenShock::IsValidSavedOutputPin(txPin);
  if (invalid || EStopSamples(txPin)) {
    if (!invalid) {
      OS_LOGE(TAG, "RF TX pin (%hhi) is also the E-Stop pin, not using it. Set another RF TX or E-Stop pin", txPin);
    }

    const int8_t boardTxPin = Board::Get().rfTxGpio;
    if (!OpenShock::IsValidOutputPin(boardTxPin) || EStopSamples(static_cast<gpio_num_t>(boardTxPin))) {
      OS_LOGE(TAG, "Configured RF TX pin (%hhi) and default pin (%hhi) are both unusable. Unable to initialize RF transmitter", txPin, boardTxPin);

      if (!invalid) {
        return true;
      }

      OS_LOGD(TAG, "Setting RF TX pin to GPIO_INVALID");
      return Config::SetRFConfigTxPin(static_cast<gpio_num_t>(OPENSHOCK_GPIO_INVALID));  // This is not a error yet, unless we are unable to save the RF TX Pin as invalid
    }

    OS_LOGW(TAG, "Configured RF TX pin (%hhi) is unusable, using default pin (%hhi)", txPin, boardTxPin);
    txPin = static_cast<gpio_num_t>(boardTxPin);
    if (invalid && !Config::SetRFConfigTxPin(txPin)) {
      OS_LOGE(TAG, "Failed to set RF TX pin in config");
      return false;
    }
  }

  // Earlier releases let the RF output be put on an LED pin. That transmits (only the LED is lost), so it keeps working
  // here, but 2.0 moves RF off such a pin and the user has to hear about it before that.
  if (PinOwnership::IsLedPin(txPin)) {
    OS_LOGE(TAG, "RF TX pin (%hhi) is also a status LED pin. Set another RF TX pin before updating to 2.0, which won't transmit on this one", txPin);
  }

  if (!TryCreateTransmitter(txPin)) {
    OS_LOGE(TAG, "Failed to initialize RF Transmitter");
    return false;
  }

  return true;
}

bool CommandHandler::Ok()
{
  auto transmitter = GetTransmitter();
  return transmitter != nullptr && transmitter->ok();
}

SetGPIOResultCode CommandHandler::SetRfTxPin(gpio_num_t txPin)
{
  if (!OpenShock::IsValidOutputPin(txPin)) {
    return SetGPIOResultCode::InvalidPin;
  }

  // Held throughout so concurrent changes can't leave config and the live pin disagreeing, or claim one pin twice
  ScopedLock pinLock(&PinOwnership::g_mutex);

  // Driving the E-Stop input as the RF output would defeat the kill switch.
  if (PinOwnership::IsEStopPin(txPin) || PinOwnership::IsLedPin(txPin)) {
    return SetGPIOResultCode::PinInUse;
  }

  gpio_num_t oldPin = static_cast<gpio_num_t>(OPENSHOCK_GPIO_INVALID);
  if (auto current = GetTransmitter(); current != nullptr) {
    oldPin = current->GetTxPin();
  }

  if (oldPin != txPin) {
    // Free the old RMT channel first: two live channels can exhaust TX channels on smaller chips.
    DestroyTransmitter();

    OS_LOGV(TAG, "Creating new RF transmitter");
    if (!TryCreateTransmitter(txPin, true)) {
      OS_LOGE(TAG, "Failed to initialize RF transmitter");

      // Keep RF working on the previous pin rather than leaving it down
      if (oldPin != GPIO_NUM_NC && !TryCreateTransmitter(oldPin)) {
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
  if (!internalSetKeepAliveEnabled(enabled)) {
    return false;
  }

  if (!Config::SetRFConfigKeepAliveEnabled(enabled)) {
    OS_LOGE(TAG, "Failed to set keep-alive enabled in config");
    return false;
  }

  return true;
}

gpio_num_t CommandHandler::GetRfTxPin()
{
  auto transmitter = GetTransmitter();
  if (transmitter != nullptr) {
    return transmitter->GetTxPin();
  }

  return Config::GetRFConfigTxPin();
}

bool CommandHandler::HandleCommand(ShockerModelType model, uint16_t shockerId, ShockerCommandType type, uint8_t intensity, uint16_t durationMs)
{
  if (EStopManager::IsEStopped()) {
    OS_LOGD(TAG, "Ignoring shocker command due to EmergencyStop being activated");
    return false;
  }

  auto transmitter = GetTransmitter();
  if (transmitter == nullptr) {
    OS_LOGW(TAG, "RF Transmitter is not initialized, ignoring command");
    return false;
  }

  bool ok = transmitter->SendCommand(model, shockerId, type, intensity, durationMs);

  ScopedLock lock__ka(&s_keepAliveMutex);

  // The keep-alive is a zero-level Vibrate, which must never reach a PET998DR (see RFTransmitter.cpp)
  if (ok && model != ShockerModelType::Petrainer998DR && s_keepAliveQueue != nullptr) {
    KnownShocker cmd {.killTask = false, .model = model, .shockerId = shockerId, .lastActivityTimestamp = OpenShock::millis() + durationMs};
    if (xQueueSend(s_keepAliveQueue, &cmd, pdMS_TO_TICKS(10)) != pdTRUE) {
      OS_LOGE(TAG, "Failed to send keep-alive command to queue");
    }
  }

  return ok;
}
