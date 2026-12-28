#include <freertos/FreeRTOS.h>

#include "led_drivers/MonoLedDriver.h"

const char* const TAG = "MonoLedDriver";

#include "BoardDescriptor.h"
#include "Chipset.h"
#include "Logging.h"

#include <driver/ledc.h>

#define OS_LEDC_TIMER LEDC_TIMER_0
#ifdef SOC_LEDC_SUPPORT_HS_MODE
#define OS_LEDC_SPEED LEDC_HIGH_SPEED_MODE
#else
#define OS_LEDC_SPEED LEDC_LOW_SPEED_MODE
#endif
#define OS_LEDC_CHANNEL    LEDC_CHANNEL_0
#define OS_LEDC_RESOLUTION LEDC_TIMER_8_BIT
#define OS_LEDC_FREQUENCY  4000  // https://en.wikipedia.org/wiki/Flicker_fusion_threshold

using namespace OpenShock;

MonoLedDriver::MonoLedDriver(gpio_num_t gpioPin, uint8_t brightness)
  : m_gpioPin(GPIO_NUM_NC)
  , m_brightness(brightness)
{
  if (gpioPin == GPIO_NUM_NC) {
    OS_LOGE(TAG, "Pin is not set");
    return;
  }

  if (!IsValidOutputPin(gpioPin)) {
    OS_LOGE(TAG, "Pin %d is not a valid output pin", gpioPin);
    return;
  }

  ledc_timer_config_t ledc_config = {
    .speed_mode      = OS_LEDC_SPEED,
    .duty_resolution = OS_LEDC_RESOLUTION,
    .timer_num       = OS_LEDC_TIMER,
    .freq_hz         = OS_LEDC_FREQUENCY,
    .clk_cfg         = LEDC_AUTO_CLK,
    .deconfigure     = false,
  };

  if (ledc_timer_config(&ledc_config) != ESP_OK) {
    OS_LOGE(TAG, "LED setup failed on GPIO %d", gpioPin);
    return;
  }

  // Inverted in the GPIO matrix, so duty 0 and the idle level of ledc_stop() mean "off" for either polarity.
  const bool activeLow = (Board::Get().flags & OPENSHOCK_BOARD_FLAG_LED_ACTIVE_LOW) != 0;

  ledc_channel_config_t ledc_channel = {
    .gpio_num    = gpioPin,
    .speed_mode  = OS_LEDC_SPEED,
    .channel     = OS_LEDC_CHANNEL,
    .intr_type   = LEDC_INTR_DISABLE,
    .timer_sel   = OS_LEDC_TIMER,
    .duty        = 0,
    .hpoint      = 0,
    .sleep_mode  = LEDC_SLEEP_MODE_NO_ALIVE_NO_PD,  // default: no output during light-sleep
    .flags       = {.output_invert = activeLow},
    .deconfigure = false,
  };

  if (ledc_channel_config(&ledc_channel) != ESP_OK) {
    OS_LOGE(TAG, "LED setup failed on GPIO %d", gpioPin);
    return;
  }

  // FreeRTOS keeps 15 characters of a task name: short enough that a two-digit pin isn't cut off
  char name[configMAX_TASK_NAME_LEN];
  snprintf(name, sizeof(name), "MonoLed-%d", static_cast<int>(gpioPin));
  if (!startTask(name, 1536)) {  // PROFILED (old per-pattern task): 0.5KB stack usage
    OS_LOGE(TAG, "[pin-%d] Failed to create task", gpioPin);
    ledc_stop(OS_LEDC_SPEED, OS_LEDC_CHANNEL, 0);
    return;
  }

  m_gpioPin = gpioPin;
}

MonoLedDriver::~MonoLedDriver()
{
  // Before the LEDC channel goes away
  if (!IsValid()) return;
  stopTask();

  ledc_stop(OS_LEDC_SPEED, OS_LEDC_CHANNEL, 0);       // TODO: Error handling
  if (isAsleep()) {
    ledc_timer_resume(OS_LEDC_SPEED, OS_LEDC_TIMER);  // Leave the timer as it was configured
  }
}

bool MonoLedDriver::enterSleep()
{
  // Output off and held low, then the timer's counter stopped: nothing toggles until exitSleep
  esp_err_t err = ledc_stop(OS_LEDC_SPEED, OS_LEDC_CHANNEL, 0);
  if (err != ESP_OK) {
    OS_LOGW(TAG, "Failed to stop the LED output for sleep: %s", esp_err_to_name(err));
    return false;
  }
  err = ledc_timer_pause(OS_LEDC_SPEED, OS_LEDC_TIMER);
  if (err != ESP_OK) {
    OS_LOGW(TAG, "Failed to pause the LED timer for sleep: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

bool MonoLedDriver::exitSleep()
{
  // The output comes back with the next apply(): ledc_update_duty enables it again
  esp_err_t err = ledc_timer_resume(OS_LEDC_SPEED, OS_LEDC_TIMER);
  if (err != ESP_OK) {
    OS_LOGW(TAG, "Failed to resume the LED timer after sleep: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

bool MonoLedDriver::apply(const State& state)
{
  esp_err_t err = ledc_set_duty(OS_LEDC_SPEED, OS_LEDC_CHANNEL, state.level ? m_brightness.load() : 0);
  if (err == ESP_OK) {
    err = ledc_update_duty(OS_LEDC_SPEED, OS_LEDC_CHANNEL);
  }
  if (err != ESP_OK) {
    OS_LOGW(TAG, "Failed to set the LED output: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}
