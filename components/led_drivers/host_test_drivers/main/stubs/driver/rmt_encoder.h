#pragma once

#include <esp_err.h>

struct rmt_encoder_t;
using rmt_encoder_handle_t = rmt_encoder_t*;
struct rmt_copy_encoder_config_t { };

esp_err_t rmt_new_copy_encoder(const rmt_copy_encoder_config_t* config, rmt_encoder_handle_t* out);
esp_err_t rmt_del_encoder(rmt_encoder_handle_t encoder);
