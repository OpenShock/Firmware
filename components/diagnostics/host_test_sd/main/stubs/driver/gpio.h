#pragma once

#include <cstdint>

enum gpio_num_t : int {
};
enum gpio_mode_t {
  GPIO_MODE_INPUT,
};
enum gpio_pullup_t {
  GPIO_PULLUP_ENABLE,
};
enum gpio_pulldown_t {
  GPIO_PULLDOWN_ENABLE,
};
struct gpio_config_t {
  uint64_t pin_bit_mask;
  gpio_mode_t mode;
  gpio_pullup_t pull_up_en;
  gpio_pulldown_t pull_down_en;
};

int gpio_config(const gpio_config_t* config);
int gpio_get_level(gpio_num_t pin);
