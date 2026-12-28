#include <freertos/FreeRTOS.h>

#include "fake_hardware.h"

#include <driver/ledc.h>
#include <driver/rmt_tx.h>
#include <freertos/task.h>

#include "unity.h"

#include <cstring>

FakeLedc Ledc;
FakeWs2812b Ws2812b;

static bool take(int& count)
{
  if (count == 0) return false;
  --count;
  return true;
}

// --- LEDC ---

static uint32_t s_nextDuty = 0;

esp_err_t ledc_timer_config(const ledc_timer_config_t* config)
{
  TEST_ASSERT_EQUAL(LEDC_TIMER_8_BIT, config->duty_resolution);
  return ESP_OK;
}
esp_err_t ledc_channel_config(const ledc_channel_config_t* config)
{
  Ledc.duty = config->duty;
  return ESP_OK;
}
esp_err_t ledc_set_duty(ledc_mode_t, ledc_channel_t, uint32_t duty)
{
  TEST_ASSERT_LESS_OR_EQUAL(255, duty);
  s_nextDuty = duty;
  return ESP_OK;
}
esp_err_t ledc_update_duty(ledc_mode_t, ledc_channel_t)
{
  if (take(Ledc.failUpdates)) return ESP_FAIL;
  ++Ledc.updates;
  if (!Ledc.paused) Ledc.duty = s_nextDuty;
  return ESP_OK;
}
esp_err_t ledc_stop(ledc_mode_t, ledc_channel_t, uint32_t idleLevel)
{
  if (take(Ledc.failStops)) return ESP_FAIL;
  TEST_ASSERT_EQUAL(0, idleLevel);
  Ledc.duty = 0;
  return ESP_OK;
}
esp_err_t ledc_timer_pause(ledc_mode_t, ledc_timer_t)
{
  Ledc.paused = true;
  return ESP_OK;
}
esp_err_t ledc_timer_resume(ledc_mode_t, ledc_timer_t)
{
  if (take(Ledc.failResumes)) return ESP_FAIL;
  Ledc.paused = false;
  return ESP_OK;
}

// --- RMT ---

static constexpr uint32_t kLatchTicks = 2800;  // 280 us at 10 MHz

void FakeWs2812b::latch()
{
  if (m_bits.size() < 24) {
    m_bits.clear();  // A cut-off frame changes nothing
    return;
  }
  for (size_t channel = 0; channel < 3; ++channel) {
    m_color[channel] = 0;
    for (size_t bit = 0; bit < 8; ++bit) {
      m_color[channel] = (m_color[channel] << 1) | (m_bits[channel * 8 + bit] ? 1 : 0);
    }
    m_sum[channel] += m_color[channel];
  }
  ++m_frames;
  m_bits.clear();
}

void FakeWs2812b::feed(const uint32_t* symbols, size_t count)
{
  for (size_t i = 0; i < count; ++i) {
    rmt_symbol_word_t symbol {.val = symbols[i]};
    if (symbol.level0 == 0) {
      if (symbol.duration0 >= kLatchTicks) latch();
      continue;
    }
    m_bits.push_back(symbol.duration0 == 8);
    TEST_ASSERT_TRUE(symbol.duration0 == 4 || symbol.duration0 == 8);  // 0.4 or 0.8 us high
    TEST_ASSERT_EQUAL(0, symbol.level1);
    if (symbol.duration1 >= kLatchTicks) latch();
  }
}

void FakeWs2812b::idle()
{
  if (!looping && xTaskGetTickCount() - m_lastTick >= pdMS_TO_TICKS(2)) latch();
}

void FakeWs2812b::send(const uint32_t* symbols, size_t count, bool loop)
{
  TEST_ASSERT_TRUE(enabled);
  TEST_ASSERT_FALSE(looping);  // It would queue behind a transmission that never ends
  idle();
  ++transmits;
  looping = loop;
  if (loop) {
    m_loop.assign(symbols, symbols + count);
    feed(symbols, count);  // Once around, so what was on the line before the loop is gone
    for (auto& sum : m_sum) sum = 0;
    m_frames = 0;
  }
  feed(symbols, count);
  m_lastTick = xTaskGetTickCount();
}

void FakeWs2812b::cutOff()
{
  if (looping) feed(m_loop.data(), 10);
  looping    = false;
  m_lastTick = xTaskGetTickCount();
}

FakeWs2812b::Shown FakeWs2812b::shown()
{
  if (looping) {
    TEST_ASSERT_EQUAL(4, m_frames);
    return {m_sum[0], m_sum[1], m_sum[2]};
  }
  latch();  // Nothing follows
  return {m_color[0] * 4, m_color[1] * 4, m_color[2] * 4};
}

esp_err_t rmt_new_tx_channel(const rmt_tx_channel_config_t* config, rmt_channel_handle_t* out)
{
  TEST_ASSERT_EQUAL(10'000'000, config->resolution_hz);
  TEST_ASSERT_FALSE(Ws2812b.exists);
  if (config->mem_block_symbols > Ws2812b.maxBlockSymbols) return ESP_ERR_NOT_FOUND;
  Ws2812b.exists = true;
  *out           = reinterpret_cast<rmt_channel_handle_t>(&Ws2812b);
  return ESP_OK;
}
esp_err_t rmt_del_channel(rmt_channel_handle_t)
{
  TEST_ASSERT_FALSE(Ws2812b.enabled);  // ESP-IDF refuses, and the channel leaks
  Ws2812b.exists = false;
  return ESP_OK;
}
esp_err_t rmt_new_copy_encoder(const rmt_copy_encoder_config_t*, rmt_encoder_handle_t* out)
{
  static int encoder;
  *out = reinterpret_cast<rmt_encoder_handle_t>(&encoder);
  return ESP_OK;
}
esp_err_t rmt_del_encoder(rmt_encoder_handle_t)
{
  return ESP_OK;
}
esp_err_t rmt_enable(rmt_channel_handle_t)
{
  TEST_ASSERT_FALSE(Ws2812b.enabled);
  if (take(Ws2812b.failEnables)) return ESP_FAIL;
  Ws2812b.enabled = true;
  return ESP_OK;
}
esp_err_t rmt_disable(rmt_channel_handle_t)
{
  TEST_ASSERT_TRUE(Ws2812b.enabled);
  if (Ws2812b.activeData != nullptr && std::memcmp(Ws2812b.activeData, Ws2812b.snapshot.data(), Ws2812b.snapshot.size()) != 0) {
    Ws2812b.bufferChanged = true;
  }
  if (take(Ws2812b.failDisables)) return ESP_FAIL;
  Ws2812b.activeData = nullptr;
  Ws2812b.cutOff();
  Ws2812b.enabled = false;
  return ESP_OK;
}
esp_err_t rmt_transmit(rmt_channel_handle_t, rmt_encoder_handle_t, const void* data, size_t size, const rmt_transmit_config_t* config)
{
  TEST_ASSERT_EQUAL(0, config->flags.eot_level);
  if (take(Ws2812b.failTransmits)) return ESP_FAIL;
  if (Ws2812b.activeData != nullptr) return ESP_ERR_INVALID_STATE;
  Ws2812b.activeData = data;
  const auto* bytes  = static_cast<const uint8_t*>(data);
  Ws2812b.snapshot.assign(bytes, bytes + size);
  size_t count = size / sizeof(rmt_symbol_word_t);
  if (Ws2812b.failWaits > 0) count = count > 10 ? 10 : count;  // Stuck part way: the wait below times out
  Ws2812b.send(static_cast<const uint32_t*>(data), count, config->loop_count == -1);
  return ESP_OK;
}
esp_err_t rmt_tx_wait_all_done(rmt_channel_handle_t, int)
{
  if (take(Ws2812b.failWaits)) return ESP_ERR_TIMEOUT;
  Ws2812b.activeData = nullptr;
  return ESP_OK;
}
