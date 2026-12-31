#include <freertos/FreeRTOS.h>

#include "radio/RFTransmitter.h"

const char* const TAG = "RFTransmitter";

#include "estop/EStopManager.h"
#include "Logging.h"

#include "radio/rmt/Sequence.h"
#include "Temporal.h"
#include <cstring>

#include <esp_err.h>
#include <soc/soc_caps.h>
#ifdef CONFIG_OPENSHOCK_CC1101_ENABLE
#include <driver/gpio.h>
#endif

#include <freertos/queue.h>

#include <algorithm>
#include <utility>
#include <vector>

const int32_t kRmtTimeoutMs = 100;
// After this many transmit failures in a row the RMT channel is presumed broken and the pending sequences are dropped
const uint32_t kMaxConsecutiveFailures = 20;
const uint32_t kMaxFailureBackoffMs    = 100;
#ifdef CONFIG_OPENSHOCK_CC1101_ENABLE
const uint32_t kMaxIdleRetries = 3;
#endif
const uint8_t kFlagOverwrite  = 1 << 0;
const uint8_t kFlagDeleteTask = 1 << 1;
const uint8_t kFlagStop       = 1 << 2;
// A Stop waits longer for a slot than other commands: the queue only stays full while the task is mid-frame
const TickType_t kStopQueueWait = pdMS_TO_TICKS(100);

using namespace OpenShock;

struct RFTransmitter::Command {
  int64_t transmitEnd;
  uint32_t seq;
  ShockerModelType modelType;
  ShockerCommandType type;
  uint16_t shockerId;
  uint8_t intensity;
  uint8_t flags;
};

static uint32_t shockerKey(ShockerModelType model, uint16_t shockerId)
{
  return (static_cast<uint32_t>(model) << 16) | shockerId;
}

RFTransmitter::RFTransmitter(gpio_num_t gpioPin)
  : m_txPin(gpioPin)
  , m_queueHandle(nullptr)
  , m_nextSeq(0)
  , m_rmtChannel(nullptr)
  , m_rmtEncoder(nullptr)
  , m_task(TAG, "RFTransmitter task")
{
  OS_LOGD(TAG, "[pin-%hhi] Creating RFTransmitter", m_txPin);

#ifdef CONFIG_OPENSHOCK_CC1101_ENABLE
  if (m_txPin == GPIO_NUM_NC) {
    OS_LOGE(TAG, "RF TX (GDO0) pin is not set");
    destroy();
    return;
  }
  if (CC1101Driver::IsSpiPin(m_txPin)) {
    OS_LOGE(TAG, "[pin-%hhi] RF TX (GDO0) pin conflicts with CC1101 SPI pins", m_txPin);
    destroy();
    return;
  }

  // Keep ESP32 output disabled with a weak pull-down on GDO0 while CC1101 resets: on reset GDO0 outputs
  // CLK_XOSC/192 until IOCFG0=0x2E is written, and a pull-down keeps the OOK carrier off instead of keyed on.
  gpio_reset_pin(m_txPin);
  gpio_set_pull_mode(m_txPin, GPIO_PULLDOWN_ONLY);
  if (m_cc1101.Init(CC1101Driver::DefaultConfig())) {
    if (!attachRmtChannel()) {
      destroy();
      return;
    }
  } else {
    // Keep the transmitter alive so the hub still boots into the captive portal / serial console;
    // RMT remains detached until TransmitTask retries initialization and configures GDO0 high-Z.
    OS_LOGE(TAG, "[pin-%hhi] CC1101 initialization failed - check wiring; will retry before transmitting", m_txPin);
  }
#else
  if (!attachRmtChannel()) {
    destroy();
    return;
  }
#endif

  m_queueHandle = xQueueCreate(CONFIG_OPENSHOCK_RF_QUEUE_SIZE, sizeof(Command));
  if (m_queueHandle == nullptr) {
    OS_LOGE(TAG, "[pin-%hhi] Failed to create queue", m_txPin);
    destroy();
    return;
  }

  // FreeRTOS keeps 15 characters of a task name: short enough that a two-digit pin isn't cut off
  char name[configMAX_TASK_NAME_LEN];
  snprintf(name, sizeof(name), "RFTx-%d", static_cast<int>(m_txPin));

  if (!m_task.startExpensive(name, CONFIG_OPENSHOCK_RF_TASK_STACK_SIZE, CONFIG_OPENSHOCK_RF_TASK_PRIORITY, [this] { TransmitTask(); })) {
    OS_LOGE(TAG, "[pin-%hhi] Failed to create task", m_txPin);
    destroy();
    return;
  }
}

RFTransmitter::~RFTransmitter()
{
  destroy();
}

bool RFTransmitter::SendCommand(ShockerModelType model, uint16_t shockerId, ShockerCommandType type, uint8_t intensity, uint16_t durationMs, bool overwriteExisting)
{
  if (m_queueHandle == nullptr) {
    OS_LOGE(TAG, "[pin-%hhi] Queue is null", m_txPin);
    return false;
  }

  uint8_t flags = overwriteExisting ? kFlagOverwrite : 0;

  // Stop logic
  bool isStop = type == ShockerCommandType::Stop;
  if (isStop) {
    OS_LOGV(TAG, "Stop command received");

    type       = ShockerCommandType::Vibrate;
    intensity  = 0;
    durationMs = CONFIG_OPENSHOCK_RF_MIN_COMMAND_DURATION_MS;
    flags      = kFlagOverwrite | kFlagStop;
  } else {
    OS_LOGD(TAG, "Command received: %u %u %u %u", std::to_underlying(model), shockerId, std::to_underlying(type), intensity);
  }

  ScopedLock lock__(&m_sendMutex);  // Bounded: both queue sends below time out

  Command cmd = Command {
    .transmitEnd = OpenShock::millis() + durationMs,
    .seq         = m_nextSeq++,
    .modelType   = model,
    .type        = type,
    .shockerId   = shockerId,
    .intensity   = intensity,
    .flags       = flags,
  };

  // A Stop jumps the queue instead of waiting behind (or being dropped after) a backlog; the task then discards the
  // older commands for that shocker still queued behind it.
  BaseType_t queued = isStop ? xQueueSendToFront(m_queueHandle, &cmd, kStopQueueWait) : xQueueSend(m_queueHandle, &cmd, pdMS_TO_TICKS(10));
  if (queued != pdTRUE) {
    OS_LOGE(TAG, "[pin-%hhi] Failed to send command to queue", m_txPin);
    return false;
  }

  return true;
}

void RFTransmitter::ClearPendingCommands()
{
  if (m_queueHandle == nullptr) {
    return;
  }

  OS_LOGI(TAG, "[pin-%hhi] Clearing pending commands", m_txPin);

  Command command;
  while (xQueueReceive(m_queueHandle, &command, 0) == pdPASS) {
  }
}

bool RFTransmitter::attachRmtChannel()
{
  if (m_rmtChannel != nullptr && m_rmtEncoder != nullptr) {
    return true;
  }

  detachRmtChannel();

  // 1 MHz resolution => 1 us tick (RF protocol timings are in microseconds).
  rmt_tx_channel_config_t channelConfig = {
    .gpio_num          = m_txPin,
    .clk_src           = RMT_CLK_SRC_DEFAULT,
    .resolution_hz     = 1'000'000,
    .mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL,  // exactly 1 memory block
    .trans_queue_depth = 4,
  };
  esp_err_t err = rmt_new_tx_channel(&channelConfig, &m_rmtChannel);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "[pin-%hhi] Failed to create RMT TX channel: %s", m_txPin, esp_err_to_name(err));
    detachRmtChannel();
    return false;
  }

  rmt_copy_encoder_config_t encoderConfig = {};
  err                                     = rmt_new_copy_encoder(&encoderConfig, &m_rmtEncoder);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "[pin-%hhi] Failed to create RMT copy encoder: %s", m_txPin, esp_err_to_name(err));
    detachRmtChannel();
    return false;
  }

  err = rmt_enable(m_rmtChannel);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "[pin-%hhi] Failed to enable RMT channel: %s", m_txPin, esp_err_to_name(err));
    detachRmtChannel();
    return false;
  }

  return true;
}

void RFTransmitter::detachRmtChannel()
{
  if (m_rmtChannel != nullptr) {
    rmt_disable(m_rmtChannel);
    rmt_del_channel(m_rmtChannel);
    m_rmtChannel = nullptr;
  }
  if (m_rmtEncoder != nullptr) {
    rmt_del_encoder(m_rmtEncoder);
    m_rmtEncoder = nullptr;
  }
#ifdef CONFIG_OPENSHOCK_CC1101_ENABLE
  if (m_txPin != GPIO_NUM_NC) {
    // Keep ESP32 output disabled with a weak pull-down on GDO0 whenever RMT is detached: avoids contention during
    // CC1101 resets and holds the OOK carrier off (instead of gpio_reset_pin's pull-up keying it on) if SPI fails mid-TX.
    gpio_reset_pin(m_txPin);
    gpio_set_pull_mode(m_txPin, GPIO_PULLDOWN_ONLY);
  }
#endif
}

void RFTransmitter::destroy()
{
  if (m_task.running()) {
    OS_LOGD(TAG, "[pin-%hhi] Stopping task", m_txPin);

    // The task blocks on its queue, so wake it with a kill command. Drop pending commands first so it always fits.
    m_task.stop([this] {
      ClearPendingCommands();

      Command cmd;
      memset(&cmd, 0, sizeof(cmd));
      cmd.flags = kFlagDeleteTask;
      if (xQueueSendToFront(m_queueHandle, &cmd, pdMS_TO_TICKS(100)) != pdTRUE) {
        OS_LOGE(TAG, "[pin-%hhi] Failed to queue task kill command", m_txPin);
      }
    });

    OS_LOGD(TAG, "[pin-%hhi] Task stopped", m_txPin);

    // Clear the queue
    ClearPendingCommands();
  }
  // Detach RMT before CC1101 Deinit so a fallback SRES cannot contend with RMT output on GDO0.
  detachRmtChannel();
#ifdef CONFIG_OPENSHOCK_CC1101_ENABLE
  m_cc1101.Deinit();
#endif
  if (m_queueHandle != nullptr) {
    vQueueDelete(m_queueHandle);
    m_queueHandle = nullptr;
  }
}

static bool addSequence(std::vector<Rmt::Sequence>& sequences, ShockerModelType modelType, uint16_t shockerId, ShockerCommandType commandType, uint8_t intensity, int64_t transmitEnd)
{
  Rmt::Sequence sequence(modelType, shockerId, transmitEnd);
  if (!sequence.is_valid()) return false;

  if (!sequence.fill(commandType, intensity)) return false;

  sequences.push_back(std::move(sequence));

  return true;
}

static bool modifySequence(std::vector<Rmt::Sequence>& sequences, ShockerModelType modelType, uint16_t shockerId, ShockerCommandType commandType, uint8_t intensity, int64_t transmitEnd)
{
  for (auto& seq : sequences) {
    if (seq.shockerModel() == modelType && seq.shockerId() == shockerId) {
      bool ok = seq.fill(commandType, intensity);
      seq.setTransmitEnd(ok ? transmitEnd : 0);  // Remove this immediately if fill didnt succeed
      return ok;                                 // Returns whether modification succeeded; caller should generate a new sequence if this fails
    }
  }

  return false;
}

// Returns false if the frame didn't go out. A failing rmt_transmit returns at once, so on failure this blocks for a
// growing back-off: the task runs above the network tasks and would otherwise spin, starving its core and flooding the
// log. `failures` counts failures in a row and is reset by a success.
static bool transmitSymbols(rmt_channel_handle_t channel, rmt_encoder_handle_t encoder, const rmt_symbol_word_t* symbols, size_t count, uint32_t& failures)
{
  rmt_transmit_config_t txConfig = {};
  txConfig.flags.eot_level       = 0;

  esp_err_t err = rmt_transmit(channel, encoder, symbols, count * sizeof(rmt_symbol_word_t), &txConfig);
  if (err == ESP_OK) {
    err = rmt_tx_wait_all_done(channel, kRmtTimeoutMs);  // Blocks by itself, so no back-off needed on its failure
    if (err == ESP_OK) {
      failures = 0;
      return true;
    }
    if (failures++ == 0) {
      OS_LOGE(TAG, "rmt_tx_wait_all_done failed: %s", esp_err_to_name(err));
    }
    // The frame may still be in flight, reading `symbols`, which the caller is free to rewrite or free once this
    // returns. Disabling the channel aborts it; enable it again for the next frame.
    rmt_disable(channel);
    rmt_enable(channel);
    return false;
  }

  // Log the first failure of a run and then every 10th
  if (failures++ % 10 == 0) {
    OS_LOGE(TAG, "rmt_transmit failed (%lu in a row): %s", static_cast<unsigned long>(failures), esp_err_to_name(err));
  }
  vTaskDelay(pdMS_TO_TICKS(std::min<uint32_t>(1U << std::min<uint32_t>(failures, 7), kMaxFailureBackoffMs)));
  return false;
}

// Sends one frame for the sequence at `cursor` (its payload, or its terminator once it expired) and advances the cursor
// round-robin. One frame per call lets the task check its queue between frames instead of between whole rounds, so a
// new command or Stop waits at most one frame rather than a frame per active shocker.
static void writeNextFrame(rmt_channel_handle_t channel, rmt_encoder_handle_t encoder, std::vector<Rmt::Sequence>& sequences, std::size_t& cursor, uint32_t& failures)
{
  if (failures >= kMaxConsecutiveFailures) {
    // Nothing is getting out; dropping them beats retrying forever. New commands get a fresh run.
    OS_LOGE(TAG, "RMT keeps failing, dropping %zu pending sequences", sequences.size());
    sequences.clear();
    failures = 0;
    cursor   = 0;
    return;
  }

  if (cursor >= sequences.size()) {
    cursor = 0;
  }

  // Indexed, not an iterator: commands received between frames may push_back and reallocate the vector.
  Rmt::Sequence& seq = sequences[cursor];

  int64_t now = OpenShock::millis();

  // Re-check EStop per frame so no payload goes out after activation.
  if (seq.transmitEnd() > now && OpenShock::EStopManager::IsEStopped()) {
    seq.setTransmitEnd(now);
  }

  int64_t timeToLive = seq.transmitEnd() - now;

  if (timeToLive > 0) {
    // Send the command
    transmitSymbols(channel, encoder, seq.payload(), seq.size(), failures);
    ++cursor;
    return;
  }

  // Remove command once it has sent out its termination sequence for long enough. A sequence that never got a
  // terminator out (a slow round skipped past the whole window, or a failed fill zeroed its end) sends one first.
  if (timeToLive <= -CONFIG_OPENSHOCK_RF_TERMINATOR_DURATION_MS && seq.terminatorSent()) {
    sequences.erase(sequences.begin() + static_cast<std::ptrdiff_t>(cursor));  // cursor now points at the next one
    return;
  }

  // Send the termination sequence to stop the shocker. Only a terminator that went out counts: after a failure it is
  // retried on its next turn, and kMaxConsecutiveFailures bounds the retries.
  if (transmitSymbols(channel, encoder, seq.terminator(), seq.size(), failures)) {
    seq.markTerminatorSent();
  }
  ++cursor;
}

#ifdef CONFIG_OPENSHOCK_CC1101_ENABLE
void RFTransmitter::ensureCc1101Idle()
{
  if (!m_cc1101.IsInitialized()) {
    return;
  }

  for (uint32_t attempt = 0; attempt < kMaxIdleRetries; ++attempt) {
    if (m_cc1101.EnterIdle()) {
      return;
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }

  // Bounded recovery: if SIDLE still did not confirm IDLE, detach RMT from GDO0 and Deinit()
  // (which issues a fallback SRES to force the PA off and clears m_initialized for clean re-init).
  OS_LOGE(TAG, "[pin-%hhi] CC1101 failed to enter IDLE after %lu attempts; detaching RMT and resetting radio", m_txPin, static_cast<unsigned long>(kMaxIdleRetries));
  detachRmtChannel();
  m_cc1101.Deinit();
}

bool RFTransmitter::ensureCc1101Tx(uint32_t& failures)
{
  const bool needsInit = !m_cc1101.IsInitialized() || !m_cc1101.VerifyConfig();
  if (needsInit) {
    // Always disconnect RMT before resetting/reinitializing CC1101 so ESP32 output never contends with reset-default GDO0.
    detachRmtChannel();
    if (m_cc1101.IsInitialized()) {
      OS_LOGW(TAG, "[pin-%hhi] CC1101 configuration lost; reinitializing radio", m_txPin);
      m_cc1101.Deinit();
    }

    if (!m_cc1101.Init(CC1101Driver::DefaultConfig())) {
      if (failures++ % 10 == 0) {
        OS_LOGE(TAG, "[pin-%hhi] CC1101 not ready (%lu failures in a row)", m_txPin, static_cast<unsigned long>(failures));
      }
      vTaskDelay(pdMS_TO_TICKS(std::min<uint32_t>(1U << std::min<uint32_t>(failures, 7), kMaxFailureBackoffMs)));
      return false;
    }
  }

  if (!attachRmtChannel()) {
    if (failures++ % 10 == 0) {
      OS_LOGE(TAG, "[pin-%hhi] Failed to attach RMT channel after CC1101 init (%lu failures in a row)", m_txPin, static_cast<unsigned long>(failures));
    }
    ensureCc1101Idle();
    vTaskDelay(pdMS_TO_TICKS(std::min<uint32_t>(1U << std::min<uint32_t>(failures, 7), kMaxFailureBackoffMs)));
    return false;
  }

  if (!m_cc1101.EnterTx()) {
    if (failures++ % 10 == 0) {
      OS_LOGE(TAG, "[pin-%hhi] CC1101 failed to enter TX (%lu failures in a row)", m_txPin, static_cast<unsigned long>(failures));
    }
    // Detach RMT and clear cached state so the next retry performs a clean full re-initialization.
    detachRmtChannel();
    m_cc1101.Deinit();
    vTaskDelay(pdMS_TO_TICKS(std::min<uint32_t>(1U << std::min<uint32_t>(failures, 7), kMaxFailureBackoffMs)));
    return false;
  }

  return true;
}
#endif

void RFTransmitter::TransmitTask()
{
  OS_LOGD(TAG, "[pin-%hhi] RMT loop running on core %d", m_txPin, xPortGetCoreID());

  bool wasEstopped     = false;
  uint32_t rmtFailures = 0;  // Transmit failures in a row
  std::size_t cursor   = 0;  // Next sequence to send a frame for
  std::vector<Rmt::Sequence> sequences;
  // (shocker key, seq) of Stops taken from the front of the queue while older commands may still be behind them.
  // Cleared once the queue drains, so it stays as small as the number of distinct shockers stopped in one backlog.
  std::vector<std::pair<uint32_t, uint32_t>> stops;
  // On the task watchdog only while it has frames to send: idle, it blocks on its queue indefinitely
  TaskUtils::TaskWatchdog watchdog(false);
  while (true) {
    if (sequences.empty()) {
      watchdog.unsubscribe();
#ifdef CONFIG_OPENSHOCK_CC1101_ENABLE
      ensureCc1101Idle();
#endif
    }

    // Receive commands
    Command cmd;
    bool drained = true;
    while (xQueueReceive(m_queueHandle, &cmd, sequences.empty() ? portMAX_DELAY : 0) == pdTRUE) {
      // Destroy task if we receive destroy command
      if ((cmd.flags & kFlagDeleteTask) != 0) {
#ifdef CONFIG_OPENSHOCK_CC1101_ENABLE
        ensureCc1101Idle();
#endif
        return;
      }

      uint32_t key = shockerKey(cmd.modelType, cmd.shockerId);
      auto stop    = std::ranges::find(stops, key, [](const auto& entry) { return entry.first; });
      if ((cmd.flags & kFlagStop) != 0) {
        if (stop == stops.end()) {
          stops.emplace_back(key, cmd.seq);
        } else if (static_cast<int32_t>(cmd.seq - stop->second) > 0) {
          stop->second = cmd.seq;
        }
      } else if (stop != stops.end() && static_cast<int32_t>(cmd.seq - stop->second) < 0) {
        continue;  // Sent before a Stop that overtook it
      }

      // Discard any command received while estopped
      if (OpenShock::EStopManager::IsEStopped()) {
        // Immediately break out to stop sequences; we can empty the queue later
        if (!wasEstopped) {
          drained = false;
          break;
        }

        // Discard next item in queue
        continue;
      }

      // EStop is clear when accepting a command; keep wasEstopped in sync so a re-trip is seen as a new edge.
      wasEstopped = false;

      if ((cmd.flags & kFlagOverwrite) != 0) {
        // Replace the sequence if it already exists
        if (modifySequence(sequences, cmd.modelType, cmd.shockerId, cmd.type, cmd.intensity, cmd.transmitEnd)) {
          continue;
        }
      }

      if (!addSequence(sequences, cmd.modelType, cmd.shockerId, cmd.type, cmd.intensity, cmd.transmitEnd)) {
        OS_LOGD(TAG, "[pin-%hhi] Failed to add sequence", m_txPin);
      }
    }

    if (drained) {
      stops.clear();
    }

    // Terminate all remaining sequences
    bool isEstopped = OpenShock::EStopManager::IsEStopped();
    if (isEstopped != wasEstopped) {
      wasEstopped = isEstopped;

      if (isEstopped) {
        // Set all sequences to transmit their terminators
        int64_t now = OpenShock::millis();
        for (auto seq = sequences.begin(); seq != sequences.end(); ++seq) {
          seq->setTransmitEnd(now);
        }
      }
    }

    if (!sequences.empty()) {
      watchdog.subscribe();
    }
    // Once stop() is requested no further frames go out (the shocker stops on its own); the task exits on the kill
    // command stop() queues.
    if (!sequences.empty() && !m_task.stopRequested()) {
      watchdog.feed();
#ifdef CONFIG_OPENSHOCK_CC1101_ENABLE
      if (!ensureCc1101Tx(rmtFailures)) {
        if (rmtFailures >= kMaxConsecutiveFailures) {
          OS_LOGE(TAG, "CC1101 keeps failing, dropping %zu pending sequences", sequences.size());
          sequences.clear();
          rmtFailures = 0;
          cursor      = 0;
          ensureCc1101Idle();
        }
        continue;
      }
      // Recheck shutdown after radio init/calibration so no new frame starts once stop() is requested.
      if (m_task.stopRequested()) {
        ensureCc1101Idle();
        continue;
      }
#endif
      writeNextFrame(m_rmtChannel, m_rmtEncoder, sequences, cursor, rmtFailures);
    }
  }
}
