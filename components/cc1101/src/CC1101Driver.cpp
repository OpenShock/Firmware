#include <freertos/FreeRTOS.h>

#include "OpenShock.h"

#ifdef CONFIG_OPENSHOCK_CC1101_ENABLE

#include "cc1101/CC1101Driver.h"

const char* const TAG = "CC1101";

#include "Logging.h"
#include "Temporal.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstring>

using namespace OpenShock;

namespace {
  // CC1101 SPI header flag bits
  constexpr uint8_t kWriteSingle = 0x00;
  constexpr uint8_t kWriteBurst  = 0x40;
  constexpr uint8_t kReadSingle  = 0x80;
  constexpr uint8_t kReadBurst   = 0xC0;  // Required when reading status registers (0x30-0x3D)

  // Configuration registers
  constexpr uint8_t kRegIocfg2   = 0x00;
  constexpr uint8_t kRegIocfg1   = 0x01;
  constexpr uint8_t kRegIocfg0   = 0x02;
  constexpr uint8_t kRegFifothr  = 0x03;
  constexpr uint8_t kRegPktctrl1 = 0x07;
  constexpr uint8_t kRegPktctrl0 = 0x08;
  constexpr uint8_t kRegFsctrl1  = 0x0B;
  constexpr uint8_t kRegFsctrl0  = 0x0C;
  constexpr uint8_t kRegFreq2    = 0x0D;
  constexpr uint8_t kRegFreq1    = 0x0E;
  constexpr uint8_t kRegFreq0    = 0x0F;
  constexpr uint8_t kRegMdmcfg4  = 0x10;
  constexpr uint8_t kRegMdmcfg3  = 0x11;
  constexpr uint8_t kRegMdmcfg2  = 0x12;
  constexpr uint8_t kRegMdmcfg1  = 0x13;
  constexpr uint8_t kRegMdmcfg0  = 0x14;
  constexpr uint8_t kRegDeviatn  = 0x15;
  constexpr uint8_t kRegMcsm2    = 0x16;
  constexpr uint8_t kRegMcsm1    = 0x17;
  constexpr uint8_t kRegMcsm0    = 0x18;
  constexpr uint8_t kRegFoccfg   = 0x19;
  constexpr uint8_t kRegBscfg    = 0x1A;
  constexpr uint8_t kRegAgcctrl2 = 0x1B;
  constexpr uint8_t kRegAgcctrl1 = 0x1C;
  constexpr uint8_t kRegAgcctrl0 = 0x1D;
  constexpr uint8_t kRegFrend1   = 0x21;
  constexpr uint8_t kRegFrend0   = 0x22;
  constexpr uint8_t kRegFscal3   = 0x23;
  constexpr uint8_t kRegFscal2   = 0x24;
  constexpr uint8_t kRegFscal1   = 0x25;
  constexpr uint8_t kRegFscal0   = 0x26;
  constexpr uint8_t kRegFstest   = 0x29;
  constexpr uint8_t kRegTest2    = 0x2C;
  constexpr uint8_t kRegTest1    = 0x2D;
  constexpr uint8_t kRegTest0    = 0x2E;
  constexpr uint8_t kRegPatable  = 0x3E;

  // Expected OOK asynchronous TX register values (all differ from CC1101 power-on defaults)
  constexpr uint8_t kValIocfg0HighZ   = 0x2E;
  constexpr uint8_t kValPktctrl0Async = 0x32;
  constexpr uint8_t kValMdmcfg2Ook    = 0x30;
  constexpr uint8_t kValFrend0Ook     = 0x11;

  // Command strobes
  constexpr uint8_t kStrobeSres  = 0x30;
  constexpr uint8_t kStrobeScal  = 0x33;
  constexpr uint8_t kStrobeStx   = 0x35;
  constexpr uint8_t kStrobeSidle = 0x36;
  constexpr uint8_t kStrobeSftx  = 0x3B;

  // Status registers (must be read with kReadBurst)
  constexpr uint8_t kStatPartnum   = 0x30;
  constexpr uint8_t kStatVersion   = 0x31;
  constexpr uint8_t kStatMarcstate = 0x35;

  // MARCSTATE values (bits 4:0)
  constexpr uint8_t kMarcIdle = 0x01;
  constexpr uint8_t kMarcTx   = 0x13;

  // Standard 26 MHz crystal on CC1101 modules
  constexpr uint64_t kXtalFreqHz = 26'000'000ULL;

  constexpr uint32_t kStateTimeoutMs     = 15;
  constexpr uint32_t kChipReadyTimeoutMs = 5;

  uint32_t computeFreqWord(uint32_t frequencyHz)
  {
    return static_cast<uint32_t>((static_cast<uint64_t>(frequencyHz) * 65536ULL + (kXtalFreqHz / 2)) / kXtalFreqHz);
  }
}  // namespace

CC1101Driver::Config CC1101Driver::DefaultConfig()
{
  return Config {
    .sckPin      = static_cast<gpio_num_t>(CONFIG_OPENSHOCK_CC1101_SPI_SCK_GPIO),
    .misoPin     = static_cast<gpio_num_t>(CONFIG_OPENSHOCK_CC1101_SPI_MISO_GPIO),
    .mosiPin     = static_cast<gpio_num_t>(CONFIG_OPENSHOCK_CC1101_SPI_MOSI_GPIO),
    .csPin       = static_cast<gpio_num_t>(CONFIG_OPENSHOCK_CC1101_SPI_CS_GPIO),
    .frequencyHz = static_cast<uint32_t>(CONFIG_OPENSHOCK_CC1101_FREQ_HZ),
    .paPower     = static_cast<uint8_t>(CONFIG_OPENSHOCK_CC1101_PA_POWER),
    .spiClockHz  = CONFIG_OPENSHOCK_CC1101_SPI_CLOCK_HZ,
  };
}

bool CC1101Driver::IsSpiPin(gpio_num_t pin)
{
  if (pin == GPIO_NUM_NC) {
    return false;
  }

  return pin == static_cast<gpio_num_t>(CONFIG_OPENSHOCK_CC1101_SPI_SCK_GPIO) || pin == static_cast<gpio_num_t>(CONFIG_OPENSHOCK_CC1101_SPI_MISO_GPIO) || pin == static_cast<gpio_num_t>(CONFIG_OPENSHOCK_CC1101_SPI_MOSI_GPIO)
      || pin == static_cast<gpio_num_t>(CONFIG_OPENSHOCK_CC1101_SPI_CS_GPIO);
}

CC1101Driver::CC1101Driver()
  : m_spiDevice(nullptr)
  , m_csPin(GPIO_NUM_NC)
  , m_misoPin(GPIO_NUM_NC)
  , m_expectedFreqWord(0)
  , m_busOwned(false)
  , m_initialized(false)
  , m_radioState(RadioState::Idle)
{
}

CC1101Driver::~CC1101Driver()
{
  Deinit();
}

bool CC1101Driver::manualReset(const Config& config)
{
  // CC1101 Datasheet Section 19.1.2 (Manual Reset):
  // Ensure clean reset even after a warm ESP32 reboot where CC1101 stayed powered.
  auto restoreAllPins = [&]() {
    gpio_set_level(config.csPin, 1);
    gpio_reset_pin(config.sckPin);
    gpio_reset_pin(config.mosiPin);
    gpio_reset_pin(config.misoPin);
    gpio_reset_pin(config.csPin);
  };

  const gpio_num_t outPins[] = {config.csPin, config.sckPin, config.mosiPin};
  for (gpio_num_t pin : outPins) {
    gpio_reset_pin(pin);
    gpio_config_t outCfg = {
      .pin_bit_mask = 1ULL << pin,
      .mode         = GPIO_MODE_OUTPUT,
      .pull_up_en   = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type    = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&outCfg) != ESP_OK) {
      restoreAllPins();
      return false;
    }
  }

  gpio_reset_pin(config.misoPin);
  gpio_config_t inCfg = {
    .pin_bit_mask = 1ULL << config.misoPin,
    .mode         = GPIO_MODE_INPUT,
    .pull_up_en   = GPIO_PULLUP_ENABLE,  // Pull-up so an unconnected MISO reads 1 instead of floating 0
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type    = GPIO_INTR_DISABLE,
  };
  if (gpio_config(&inCfg) != ESP_OK) {
    restoreAllPins();
    return false;
  }

  gpio_set_level(config.sckPin, 0);
  gpio_set_level(config.mosiPin, 0);
  gpio_set_level(config.csPin, 1);
  esp_rom_delay_us(10);
  const int misoWhileCsHigh = gpio_get_level(config.misoPin);

  gpio_set_level(config.csPin, 0);
  esp_rom_delay_us(10);
  gpio_set_level(config.csPin, 1);
  esp_rom_delay_us(50);

  // Pull CSN low and wait for SO (MISO) to drop low (CHIP_RDYn = 0, crystal oscillator ready).
  gpio_set_level(config.csPin, 0);
  int64_t readyDeadline = OpenShock::millis() + 20;
  bool chipReady        = false;
  while (OpenShock::millis() < readyDeadline) {
    if (gpio_get_level(config.misoPin) == 0) {
      chipReady = true;
      break;
    }
    esp_rom_delay_us(100);
  }
  const int misoWhileCsLow = gpio_get_level(config.misoPin);
  gpio_set_level(config.csPin, 1);
  esp_rom_delay_us(10);

  OS_LOGI(TAG, "Reset check: MISO(CS=HIGH)=%d MISO(CS=LOW)=%d chipReady=%d", misoWhileCsHigh, misoWhileCsLow, chipReady ? 1 : 0);

  if (!chipReady) {
    OS_LOGE(
      TAG,
      "CC1101 CHIP_RDYn timed out during reset (MISO(CS=HIGH)=%d MISO(CS=LOW)=%d) - check 3.3V, GND, SCK(%d), MISO(%d), MOSI(%d), CS(%d)",
      misoWhileCsHigh,
      misoWhileCsLow,
      static_cast<int>(config.sckPin),
      static_cast<int>(config.misoPin),
      static_cast<int>(config.mosiPin),
      static_cast<int>(config.csPin)
    );
    restoreAllPins();
    return false;
  }

  // Release SCK/MOSI/MISO for SPI2, while keeping CSN configured as output HIGH (managed manually).
  gpio_reset_pin(config.sckPin);
  gpio_reset_pin(config.mosiPin);
  gpio_reset_pin(config.misoPin);
  return true;
}

bool CC1101Driver::waitChipReady(uint32_t timeoutMs)
{
  int64_t deadline = OpenShock::millis() + static_cast<int64_t>(timeoutMs);
  while (gpio_get_level(m_misoPin) != 0) {
    if (OpenShock::millis() >= deadline) {
      return false;
    }
    esp_rom_delay_us(10);
  }
  return true;
}

void CC1101Driver::runBitBangDiagnostic(const Config& config)
{
  // Slow ~50 kHz software SPI probe on the exact same pins to separate SPI driver issues from wiring issues.
  auto bitBangReadStatus = [&](uint8_t reg, uint8_t& statusByte, uint8_t& valByte) {
    auto xferByte = [&](uint8_t out) -> uint8_t {
      uint8_t in = 0;
      for (int bit = 7; bit >= 0; --bit) {
        gpio_set_level(config.mosiPin, (out >> bit) & 1);
        esp_rom_delay_us(10);
        gpio_set_level(config.sckPin, 1);
        esp_rom_delay_us(5);
        in = static_cast<uint8_t>((in << 1) | (gpio_get_level(config.misoPin) & 1));
        esp_rom_delay_us(5);
        gpio_set_level(config.sckPin, 0);
      }
      return in;
    };

    gpio_set_level(config.csPin, 0);
    int64_t deadline = OpenShock::millis() + 10;
    while (gpio_get_level(config.misoPin) != 0 && OpenShock::millis() < deadline) {
      esp_rom_delay_us(10);
    }
    statusByte = xferByte(reg | kReadBurst);
    valByte    = xferByte(0x00);
    esp_rom_delay_us(10);
    gpio_set_level(config.csPin, 1);
    esp_rom_delay_us(20);
  };

  const gpio_num_t outPins[] = {config.csPin, config.sckPin, config.mosiPin};
  for (gpio_num_t pin : outPins) {
    gpio_reset_pin(pin);
    gpio_config_t cfg = {
      .pin_bit_mask = 1ULL << pin,
      .mode         = GPIO_MODE_OUTPUT,
      .pull_up_en   = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
  }
  gpio_set_level(config.csPin, 1);
  gpio_set_level(config.sckPin, 0);
  gpio_set_level(config.mosiPin, 0);

  gpio_reset_pin(config.misoPin);
  gpio_config_t inCfg = {
    .pin_bit_mask = 1ULL << config.misoPin,
    .mode         = GPIO_MODE_INPUT,
    .pull_up_en   = GPIO_PULLUP_ENABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type    = GPIO_INTR_DISABLE,
  };
  gpio_config(&inCfg);
  esp_rom_delay_us(50);

  uint8_t pSt = 0, pVal = 0, vSt = 0, vVal = 0;
  bitBangReadStatus(kStatPartnum, pSt, pVal);
  bitBangReadStatus(kStatVersion, vSt, vVal);
  OS_LOGW(TAG, "BitBang(50kHz) diagnostic: PARTNUM=[st=0x%02X val=0x%02X] VERSION=[st=0x%02X val=0x%02X]", pSt, pVal, vSt, vVal);

  // Restore all probed SPI pins so diagnostic probing leaves no active outputs behind.
  gpio_set_level(config.csPin, 1);
  gpio_reset_pin(config.sckPin);
  gpio_reset_pin(config.mosiPin);
  gpio_reset_pin(config.misoPin);
  gpio_reset_pin(config.csPin);
}

bool CC1101Driver::Init(const Config& config)
{
  if (m_initialized) {
    return true;
  }

  if (config.sckPin == GPIO_NUM_NC || config.misoPin == GPIO_NUM_NC || config.mosiPin == GPIO_NUM_NC || config.csPin == GPIO_NUM_NC) {
    OS_LOGE(TAG, "Invalid CC1101 SPI pin configuration (SCK=%d MISO=%d MOSI=%d CS=%d)", static_cast<int>(config.sckPin), static_cast<int>(config.misoPin), static_cast<int>(config.mosiPin), static_cast<int>(config.csPin));
    return false;
  }

  if (!manualReset(config)) {
    runBitBangDiagnostic(config);
    return false;
  }

  m_csPin   = config.csPin;
  m_misoPin = config.misoPin;

  spi_bus_config_t busConfig = {};
  busConfig.mosi_io_num      = config.mosiPin;
  busConfig.miso_io_num      = config.misoPin;
  busConfig.sclk_io_num      = config.sckPin;
  busConfig.quadwp_io_num    = -1;
  busConfig.quadhd_io_num    = -1;
  busConfig.max_transfer_sz  = 32;

  esp_err_t err = spi_bus_initialize(SPI2_HOST, &busConfig, SPI_DMA_DISABLED);
  if (err == ESP_OK) {
    m_busOwned = true;
  } else if (err == ESP_ERR_INVALID_STATE) {
    // Bus already initialized elsewhere; attach device without taking ownership of the bus.
    m_busOwned = false;
  } else {
    OS_LOGE(TAG, "spi_bus_initialize(SPI2_HOST) failed: %s", esp_err_to_name(err));
    Deinit();
    return false;
  }

  // Keep a weak pull-up on MISO so an unconnected line reads HIGH (0xFF) instead of floating LOW (0x00).
  gpio_pullup_en(config.misoPin);

  spi_device_interface_config_t devConfig = {};
  devConfig.mode                          = 0;
  devConfig.clock_speed_hz                = std::clamp(config.spiClockHz, 100'000, 6'500'000);
  // Manage CSN manually so we can honor CC1101's CHIP_RDYn (MISO == LOW) handshake before every transaction.
  devConfig.spics_io_num     = -1;
  devConfig.cs_ena_pretrans  = 0;
  devConfig.cs_ena_posttrans = 0;
  devConfig.queue_size       = 1;

  err = spi_bus_add_device(SPI2_HOST, &devConfig, &m_spiDevice);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "spi_bus_add_device failed: %s", esp_err_to_name(err));
    Deinit();
    return false;
  }

  // Soft reset and wait for oscillator startup
  uint8_t sresStatus = 0;
  if (!strobe(kStrobeSres, &sresStatus)) {
    OS_LOGE(TAG, "Failed to send SRES strobe");
    Deinit();
    runBitBangDiagnostic(config);
    return false;
  }
  vTaskDelay(pdMS_TO_TICKS(5));

  uint8_t partnum = 0, partStatus = 0;
  uint8_t version = 0, verStatus = 0;
  if (!readStatusReg(kStatPartnum, partnum, &partStatus) || !readStatusReg(kStatVersion, version, &verStatus)) {
    OS_LOGE(TAG, "Failed to read CC1101 PARTNUM/VERSION");
    Deinit();
    runBitBangDiagnostic(config);
    return false;
  }

  if (version == 0x00 || version == 0xFF) {
    OS_LOGE(
      TAG,
      "CC1101 not detected on SPI (SRES_ST=0x%02X PARTNUM=[st=0x%02X val=0x%02X] VERSION=[st=0x%02X val=0x%02X]) - check 3.3V, GND, SCK(%d), MISO(%d), MOSI(%d), CS(%d)",
      sresStatus,
      partStatus,
      partnum,
      verStatus,
      version,
      static_cast<int>(config.sckPin),
      static_cast<int>(config.misoPin),
      static_cast<int>(config.mosiPin),
      static_cast<int>(config.csPin)
    );
    Deinit();
    runBitBangDiagnostic(config);
    return false;
  }

  OS_LOGI(TAG, "CC1101 detected (PARTNUM=0x%02X, VERSION=0x%02X, STATUS=0x%02X)", partnum, version, verStatus);

  if (!configureOokAsyncTx(config.frequencyHz, config.paPower)) {
    OS_LOGE(TAG, "Failed to configure CC1101 for OOK asynchronous TX");
    Deinit();
    return false;
  }

  m_expectedFreqWord = computeFreqWord(config.frequencyHz);
  m_initialized      = true;
  m_radioState       = RadioState::Idle;
  OS_LOGI(
    TAG,
    "CC1101 ready: %lu Hz OOK async TX (PA=0x%02X, SPI SCK=%d MISO=%d MOSI=%d CS=%d)",
    static_cast<unsigned long>(config.frequencyHz),
    config.paPower,
    static_cast<int>(config.sckPin),
    static_cast<int>(config.misoPin),
    static_cast<int>(config.mosiPin),
    static_cast<int>(config.csPin)
  );
  return true;
}

void CC1101Driver::Deinit()
{
  if (m_spiDevice != nullptr) {
    if (m_initialized && !EnterIdle()) {
      // SIDLE did not confirm IDLE; issue a best-effort SRES so the PA is forced off before releasing SPI.
      OS_LOGW(TAG, "EnterIdle failed during Deinit; issuing fallback SRES");
      strobe(kStrobeSres);
    }
    spi_bus_remove_device(m_spiDevice);
    m_spiDevice = nullptr;
  }

  if (m_busOwned) {
    spi_bus_free(SPI2_HOST);
    m_busOwned = false;
  }

  if (m_csPin != GPIO_NUM_NC) {
    gpio_set_level(m_csPin, 1);
    gpio_reset_pin(m_csPin);
    m_csPin = GPIO_NUM_NC;
  }

  m_misoPin          = GPIO_NUM_NC;
  m_expectedFreqWord = 0;
  m_initialized      = false;
  m_radioState       = RadioState::Idle;
}

bool CC1101Driver::transfer(const uint8_t* tx, uint8_t* rx, std::size_t len)
{
  if (m_spiDevice == nullptr || m_csPin == GPIO_NUM_NC || m_misoPin == GPIO_NUM_NC || tx == nullptr || len == 0 || len > 17) {
    return false;
  }

  gpio_set_level(m_csPin, 0);
  if (!waitChipReady(kChipReadyTimeoutMs)) {
    esp_rom_delay_us(1);
    gpio_set_level(m_csPin, 1);
    esp_rom_delay_us(1);
    OS_LOGW(TAG, "CC1101 CHIP_RDYn timed out before SPI transfer");
    return false;
  }

  spi_transaction_t t = {};
  t.length            = len * 8;
  t.tx_buffer         = tx;
  t.rx_buffer         = rx;

  esp_err_t err = spi_device_polling_transmit(m_spiDevice, &t);

  esp_rom_delay_us(1);
  gpio_set_level(m_csPin, 1);
  esp_rom_delay_us(1);

  return err == ESP_OK;
}

bool CC1101Driver::strobe(uint8_t cmd, uint8_t* statusOut)
{
  uint8_t rx = 0;
  if (!transfer(&cmd, &rx, 1)) {
    return false;
  }
  if (statusOut != nullptr) {
    *statusOut = rx;
  }
  return true;
}

bool CC1101Driver::writeReg(uint8_t reg, uint8_t value)
{
  const uint8_t tx[2] = {static_cast<uint8_t>(reg | kWriteSingle), value};
  uint8_t rx[2]       = {};
  return transfer(tx, rx, sizeof(tx));
}

bool CC1101Driver::writeBurst(uint8_t reg, const uint8_t* data, std::size_t len)
{
  if (data == nullptr || len == 0 || len > 16) {
    return false;
  }

  uint8_t txBuf[17];
  uint8_t rxBuf[17];
  txBuf[0] = reg | kWriteBurst;
  std::memcpy(txBuf + 1, data, len);
  return transfer(txBuf, rxBuf, len + 1);
}

bool CC1101Driver::readReg(uint8_t reg, uint8_t& out)
{
  const uint8_t tx[2] = {static_cast<uint8_t>(reg | kReadSingle), 0x00};
  uint8_t rx[2]       = {};
  if (!transfer(tx, rx, sizeof(tx))) {
    return false;
  }
  out = rx[1];
  return true;
}

bool CC1101Driver::readStatusReg(uint8_t reg, uint8_t& out, uint8_t* statusOut)
{
  const uint8_t tx[2] = {static_cast<uint8_t>(reg | kReadBurst), 0x00};
  uint8_t rx[2]       = {};
  if (!transfer(tx, rx, sizeof(tx))) {
    return false;
  }
  if (statusOut != nullptr) {
    *statusOut = rx[0];
  }
  out = rx[1];
  return true;
}

bool CC1101Driver::readMarcState(uint8_t& state)
{
  // TI CC1101 Errata SWRZ020E: status registers can momentarily read corrupt values during
  // internal state transitions; read until two consecutive samples agree.
  uint8_t prev = 0xFF;
  for (int i = 0; i < 6; ++i) {
    uint8_t curr = 0;
    if (!readStatusReg(kStatMarcstate, curr)) {
      return false;
    }
    curr &= 0x1F;
    if (curr == prev) {
      state = curr;
      return true;
    }
    prev = curr;
  }
  state = prev;
  return true;
}

bool CC1101Driver::waitForState(uint8_t targetState, uint32_t timeoutMs)
{
  int64_t deadline = OpenShock::millis() + static_cast<int64_t>(timeoutMs);
  while (true) {
    uint8_t state = 0;
    if (!readMarcState(state)) {
      return false;
    }
    if (state == targetState) {
      return true;
    }
    if (OpenShock::millis() >= deadline) {
      OS_LOGW(TAG, "Timed out waiting for MARCSTATE 0x%02X (current=0x%02X)", targetState, state);
      return false;
    }
    esp_rom_delay_us(100);
  }
}

bool CC1101Driver::configureOokAsyncTx(uint32_t frequencyHz, uint8_t paPower)
{
  if (!strobe(kStrobeSidle) || !waitForState(kMarcIdle, kStateTimeoutMs)) {
    OS_LOGE(TAG, "CC1101 failed to enter IDLE before configuration");
    return false;
  }

  // FREQ = round(frequencyHz * 2^16 / 26 MHz). For 433.92 MHz -> 0x10B071 (433.91983 MHz).
  const uint32_t freqWord = computeFreqWord(frequencyHz);

  const struct {
    uint8_t reg;
    uint8_t val;
  } regs[] = {
    // High-Z on GDO2/GDO1/GDO0 in IDLE so GDO0 never drives against the ESP32 RMT pin.
    // In TX asynchronous serial mode (PKTCTRL0.PKT_FORMAT=3), CC1101 automatically uses GDO0 as TX data input.
    {  kRegIocfg2,                               kValIocfg0HighZ},
    {  kRegIocfg1,                               kValIocfg0HighZ},
    {  kRegIocfg0,                               kValIocfg0HighZ},
    { kRegFifothr,                                          0x47},
    {kRegPktctrl1,                                          0x00},
    {kRegPktctrl0,                             kValPktctrl0Async}, // Async serial mode (PKT_FORMAT=3), infinite packet length, no CRC, no whitening
    { kRegFsctrl1,                                          0x06},
    { kRegFsctrl0,                                          0x00},
    {   kRegFreq2, static_cast<uint8_t>((freqWord >> 16) & 0xFF)},
    {   kRegFreq1,  static_cast<uint8_t>((freqWord >> 8) & 0xFF)},
    {   kRegFreq0,         static_cast<uint8_t>(freqWord & 0xFF)},
    { kRegMdmcfg4,                                          0xC8}, // ~10 kBaud symbol rate for clean 200+ us OOK edges
    { kRegMdmcfg3,                                          0x93},
    { kRegMdmcfg2,                                kValMdmcfg2Ook}, // ASK/OOK modulation, no preamble/sync
    { kRegMdmcfg1,                                          0x22},
    { kRegMdmcfg0,                                          0xF8},
    { kRegDeviatn,                                          0x00},
    {   kRegMcsm2,                                          0x07},
    {   kRegMcsm1,                                          0x00}, // Always clear CCA, stay IDLE after TX
    {   kRegMcsm0,                                          0x18}, // FS_AUTOCAL = 01 (calibrate automatically on IDLE -> TX)
    {  kRegFoccfg,                                          0x16},
    {   kRegBscfg,                                          0x6C},
    {kRegAgcctrl2,                                          0x03},
    {kRegAgcctrl1,                                          0x00},
    {kRegAgcctrl0,                                          0x91},
    {  kRegFrend1,                                          0x56},
    {  kRegFrend0,                                 kValFrend0Ook}, // LODIV_BUF_CURRENT_TX=1, PA_POWER=1 (logic 0 -> PATABLE[0], logic 1 -> PATABLE[1])
    {  kRegFscal3,                                          0xE9},
    {  kRegFscal2,                                          0x2A},
    {  kRegFscal1,                                          0x00},
    {  kRegFscal0,                                          0x1F},
    {  kRegFstest,                                          0x59},
    {   kRegTest2,                                          0x81},
    {   kRegTest1,                                          0x35},
    {   kRegTest0,                                          0x09},
  };

  for (const auto& r : regs) {
    if (!writeReg(r.reg, r.val)) {
      OS_LOGE(TAG, "Failed to write CC1101 reg 0x%02X", r.reg);
      return false;
    }
  }

  // OOK PATABLE: index 0 = 0x00 (carrier OFF for logic 0), index 1 = paPower (carrier ON for logic 1).
  const uint8_t paTable[8] = {0x00, paPower, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  if (!writeBurst(kRegPatable, paTable, sizeof(paTable))) {
    OS_LOGE(TAG, "Failed to write CC1101 PATABLE");
    return false;
  }

  // Read back critical registers to verify SPI writes took effect.
  uint8_t iocfg0   = 0;
  uint8_t pktctrl0 = 0;
  uint8_t mdmcfg2  = 0;
  uint8_t frend0   = 0;
  if (!readReg(kRegIocfg0, iocfg0) || !readReg(kRegPktctrl0, pktctrl0) || !readReg(kRegMdmcfg2, mdmcfg2) || !readReg(kRegFrend0, frend0)) {
    OS_LOGE(TAG, "Failed to verify CC1101 configuration registers");
    return false;
  }
  if (iocfg0 != kValIocfg0HighZ || pktctrl0 != kValPktctrl0Async || mdmcfg2 != kValMdmcfg2Ook || frend0 != kValFrend0Ook) {
    OS_LOGE(TAG, "CC1101 register verify mismatch (IOCFG0=0x%02X PKTCTRL0=0x%02X MDMCFG2=0x%02X FREND0=0x%02X)", iocfg0, pktctrl0, mdmcfg2, frend0);
    return false;
  }

  // Run an initial synthesizer calibration and return to IDLE.
  if (!strobe(kStrobeScal) || !waitForState(kMarcIdle, kStateTimeoutMs)) {
    OS_LOGE(TAG, "CC1101 initial frequency calibration failed");
    strobe(kStrobeSidle);
    return false;
  }

  return true;
}

bool CC1101Driver::VerifyConfig()
{
  if (!m_initialized) {
    return false;
  }

  uint8_t iocfg0   = 0;
  uint8_t pktctrl0 = 0;
  uint8_t mdmcfg2  = 0;
  uint8_t frend0   = 0;
  uint8_t freq2    = 0;
  uint8_t freq1    = 0;
  uint8_t freq0    = 0;

  if (!readReg(kRegIocfg0, iocfg0) || !readReg(kRegPktctrl0, pktctrl0) || !readReg(kRegMdmcfg2, mdmcfg2) || !readReg(kRegFrend0, frend0) || !readReg(kRegFreq2, freq2) || !readReg(kRegFreq1, freq1) || !readReg(kRegFreq0, freq0)) {
    OS_LOGW(TAG, "Failed to read CC1101 configuration registers during health check");
    m_radioState = RadioState::Unknown;
    return false;
  }

  const uint32_t freqWord = (static_cast<uint32_t>(freq2) << 16) | (static_cast<uint32_t>(freq1) << 8) | static_cast<uint32_t>(freq0);
  if (iocfg0 != kValIocfg0HighZ || pktctrl0 != kValPktctrl0Async || mdmcfg2 != kValMdmcfg2Ook || frend0 != kValFrend0Ook || freqWord != m_expectedFreqWord) {
    OS_LOGW(TAG, "CC1101 configuration lost (IOCFG0=0x%02X PKTCTRL0=0x%02X MDMCFG2=0x%02X FREND0=0x%02X FREQ=0x%06lX)", iocfg0, pktctrl0, mdmcfg2, frend0, static_cast<unsigned long>(freqWord));
    m_radioState = RadioState::Unknown;
    return false;
  }

  return true;
}

bool CC1101Driver::EnterTx()
{
  if (!m_initialized) {
    return false;
  }
  if (m_radioState == RadioState::Tx) {
    return true;
  }

  if (strobe(kStrobeStx) && waitForState(kMarcTx, kStateTimeoutMs)) {
    m_radioState = RadioState::Tx;
    return true;
  }

  // Recovery path: clear any latched TX state and retry once.
  strobe(kStrobeSidle);
  waitForState(kMarcIdle, kStateTimeoutMs);
  strobe(kStrobeSftx);

  if (strobe(kStrobeStx) && waitForState(kMarcTx, kStateTimeoutMs)) {
    m_radioState = RadioState::Tx;
    return true;
  }

  OS_LOGE(TAG, "CC1101 failed to enter TX mode");
  if (strobe(kStrobeSidle) && waitForState(kMarcIdle, kStateTimeoutMs)) {
    m_radioState = RadioState::Idle;
  } else {
    m_radioState = RadioState::Unknown;
  }
  return false;
}

bool CC1101Driver::EnterIdle()
{
  if (!m_initialized) {
    return true;
  }
  if (m_radioState == RadioState::Idle) {
    return true;
  }

  for (int attempt = 0; attempt < 2; ++attempt) {
    if (strobe(kStrobeSidle) && waitForState(kMarcIdle, kStateTimeoutMs)) {
      m_radioState = RadioState::Idle;
      return true;
    }
  }

  // Do not mark IDLE unless confirmed; callers (including Deinit) must know the radio may still be transmitting.
  m_radioState = RadioState::Unknown;
  OS_LOGW(TAG, "CC1101 failed to confirm IDLE transition");
  return false;
}

#endif  // CONFIG_OPENSHOCK_CC1101_ENABLE
