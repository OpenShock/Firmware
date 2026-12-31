#pragma once

#include "OpenShock.h"

#include <hal/gpio_types.h>

#include <cstddef>
#include <cstdint>

struct spi_device_t;

namespace OpenShock {
  /// @brief SPI driver for the TI CC1101 sub-GHz transceiver configured in 433.92 MHz OOK
  ///        asynchronous serial TX mode, where ESP32 RMT drives the CC1101 GDO0 pin directly.
  class CC1101Driver {
    DISABLE_COPY(CC1101Driver);
    DISABLE_MOVE(CC1101Driver);

  public:
    struct Config {
      gpio_num_t sckPin;
      gpio_num_t misoPin;
      gpio_num_t mosiPin;
      gpio_num_t csPin;
      uint32_t frequencyHz;
      uint8_t paPower;
      int spiClockHz;
    };

    /// @brief Returns the build-time Kconfig CC1101 configuration.
    static Config DefaultConfig();

    /// @brief Returns true if `pin` is one of the configured CC1101 SPI GPIOs.
    static bool IsSpiPin(gpio_num_t pin);

    CC1101Driver();
    ~CC1101Driver();

    /// @brief Initializes SPI2, resets and detects the CC1101, and loads 433.92 MHz OOK async TX registers.
    ///        Caller must ensure no external output is driving GDO0 while Init() resets the chip.
    bool Init(const Config& config);

    /// @brief Transitions CC1101 to IDLE (falling back to SRES if SIDLE fails) and releases SPI resources.
    ///        Caller should ensure no external output is driving GDO0 in case fallback SRES runs.
    void Deinit();

    inline bool IsInitialized() const { return m_initialized; }
    inline bool IsInTx() const { return m_radioState == RadioState::Tx; }

    /// @brief Verifies critical CC1101 registers still match the expected OOK async TX configuration
    ///        (detects a radio-only reset or brownout).
    bool VerifyConfig();

    /// @brief Transitions CC1101 into TX mode (auto-calibrating via MCSM0.FS_AUTOCAL) and waits until MARCSTATE == TX.
    bool EnterTx();

    /// @brief Transitions CC1101 into IDLE (PA off) and waits until MARCSTATE == IDLE.
    ///        Preserves non-IDLE state on failure so callers (including Deinit) can retry.
    bool EnterIdle();

  private:
    enum class RadioState : uint8_t {
      Idle,
      Tx,
      Unknown,
    };

    bool manualReset(const Config& config);
    bool waitChipReady(uint32_t timeoutMs);
    bool transfer(const uint8_t* tx, uint8_t* rx, std::size_t len);
    bool strobe(uint8_t cmd, uint8_t* statusOut = nullptr);
    bool writeReg(uint8_t reg, uint8_t value);
    bool writeBurst(uint8_t reg, const uint8_t* data, std::size_t len);
    bool readReg(uint8_t reg, uint8_t& out);
    bool readStatusReg(uint8_t reg, uint8_t& out, uint8_t* statusOut = nullptr);
    bool readMarcState(uint8_t& state);
    bool waitForState(uint8_t targetState, uint32_t timeoutMs);
    bool configureOokAsyncTx(uint32_t frequencyHz, uint8_t paPower);
    void runBitBangDiagnostic(const Config& config);

    spi_device_t* m_spiDevice;
    gpio_num_t m_csPin;
    gpio_num_t m_misoPin;
    uint32_t m_expectedFreqWord;
    bool m_busOwned;
    bool m_initialized;
    RadioState m_radioState;
  };
}  // namespace OpenShock
