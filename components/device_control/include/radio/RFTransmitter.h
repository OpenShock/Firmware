#pragma once

#include "enums/ShockerCommandType.h"
#include "enums/ShockerModelType.h"
#include "estop/EStopManager.h"
#include "OpenShock.h"
#include "util/ManagedTask.h"

#include <driver/rmt_encoder.h>
#include <driver/rmt_tx.h>
#include <hal/gpio_types.h>

#include <freertos/queue.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace OpenShock::Rmt {
  class Sequence;
}  // namespace OpenShock::Rmt

namespace OpenShock {
  class RFTransmitter {
    DISABLE_COPY(RFTransmitter);
    DISABLE_MOVE(RFTransmitter);

  public:
    RFTransmitter(gpio_num_t gpioPin);
    ~RFTransmitter();

    inline gpio_num_t GetTxPin() const { return m_txPin; }

    inline bool ok() const { return m_txPin != GPIO_NUM_NC && m_queueHandle != nullptr && m_channelOk.load(std::memory_order_relaxed) && m_task.running(); }

    /// @param overwriteExisting Replace what the shocker is being sent. False drops the command instead if there is
    ///                          anything, including the terminators of the last one (keep-alives).
    /// @param estopCount EStopManager::ActivationCount() from before the caller checked that the E-Stop is clear. The
    ///                   command is dropped if the E-Stop activates after that, however briefly.
    bool SendCommand(ShockerModelType model, uint16_t shockerId, ShockerCommandType type, uint8_t intensity, uint16_t durationMs, bool overwriteExisting = true, uint32_t estopCount = EStopManager::ActivationCount());
    void ClearPendingCommands();

  private:
    void destroy();
    void TransmitTask();

    // The RMT channel belongs to the constructor, then to the task until it exited, then to destroy()
    esp_err_t openChannel();
    void closeChannel();
    void restartChannel();
    bool transmitSymbols(const rmt_symbol_word_t* symbols, std::size_t count, uint32_t& failures);
    void writeNextFrame(std::vector<Rmt::Sequence>& sequences, std::size_t& cursor, uint32_t& failures);

    struct Command;

    gpio_num_t m_txPin;
    QueueHandle_t m_queueHandle;
    // Held from taking a command's sequence number until it is queued, so queue order matches sequence order: an
    // older command can't be queued after a newer Stop was processed (and its stop record cleared on an empty queue).
    SimpleMutex m_sendMutex;
    // Next command's sequence number, guarded by m_sendMutex. Lets the task tell which queued commands are older than
    // a Stop that jumped the queue. Wraps freely: it is only compared wrap-safely ((int32_t)(a - b)), between a Stop
    // and commands queued with it, which are at most the queue depth apart.
    uint32_t m_nextSeq;
    rmt_channel_handle_t m_rmtChannel;  // Null while a broken channel could not be reopened; the task keeps trying
    std::atomic<bool> m_channelOk;      // Mirrors m_rmtChannel != nullptr for ok(), which runs on other tasks
    rmt_encoder_handle_t m_rmtEncoder;
    ManagedTask m_task;
  };
}  // namespace OpenShock
