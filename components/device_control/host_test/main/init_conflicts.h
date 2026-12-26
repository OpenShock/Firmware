#pragma once

#include <hal/gpio_types.h>

// Each boots a fresh CommandHandler (once per process) with the settings in host_fakes.h, and returns the pin RF ended up
// on, or GPIO_NUM_NC if it isn't working.
gpio_num_t InitRfOnEStopPin();
gpio_num_t InitRfOnLedPin();
