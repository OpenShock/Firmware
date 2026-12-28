#pragma once

// The part of ESP-IDF's RMT transmitter RgbLedDriver uses, implemented in fake_hardware.cpp
#include "driver/rmt_encoder.h"

#include <esp_err.h>

#include <cstddef>
#include <cstdint>

struct rmt_channel_t;
using rmt_channel_handle_t = rmt_channel_t*;

union rmt_symbol_word_t {
  struct {
    uint16_t duration0 : 15;
    uint16_t level0    : 1;
    uint16_t duration1 : 15;
    uint16_t level1    : 1;
  };
  uint32_t val;
};

struct rmt_tx_channel_config_t {
  int gpio_num;
  int clk_src;
  uint32_t resolution_hz;
  size_t mem_block_symbols;
  size_t trans_queue_depth;
  int intr_priority;
  struct {
    uint32_t invert_out : 1;
  } flags;
};
struct rmt_transmit_config_t {
  int loop_count;
  struct {
    uint32_t eot_level : 1;
  } flags;
};

esp_err_t rmt_new_tx_channel(const rmt_tx_channel_config_t* config, rmt_channel_handle_t* out);
esp_err_t rmt_del_channel(rmt_channel_handle_t channel);
esp_err_t rmt_enable(rmt_channel_handle_t channel);
esp_err_t rmt_disable(rmt_channel_handle_t channel);
esp_err_t rmt_transmit(rmt_channel_handle_t channel, rmt_encoder_handle_t encoder, const void* data, size_t size, const rmt_transmit_config_t* config);
esp_err_t rmt_tx_wait_all_done(rmt_channel_handle_t channel, int timeoutMs);
