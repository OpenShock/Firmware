#include <freertos/FreeRTOS.h>

#include "fake_hardware.h"
#include "led_drivers/MonoLedDriver.h"
#include "unity.h"

#include <freertos/task.h>

using namespace OpenShock;

static constexpr MonoLedDriver::State kOn[] = {
  {true, 100'000}
};

static void settle(int ms = 50)
{
  vTaskDelay(pdMS_TO_TICKS(ms));
}

TEST_CASE("The built-in LED blinks at its brightness", "[led][mono]")
{
  Ledc = {};
  MonoLedDriver led(GPIO_NUM_4, 40);
  TEST_ASSERT_TRUE(led.IsValid());
  const MonoLedDriver::State blink[] = {
    { true, 200},
    {false, 200}
  };
  led.SetPattern(blink);
  settle(100);
  TEST_ASSERT_EQUAL(40, Ledc.duty);
  settle(200);
  TEST_ASSERT_EQUAL(0, Ledc.duty);
  settle(200);
  TEST_ASSERT_EQUAL(40, Ledc.duty);

  led.SetBrightness(255);
  led.SetPattern(kOn);
  settle();
  TEST_ASSERT_EQUAL(255, Ledc.duty);
  led.SetBrightness(0);
  led.SetPattern(kOn);
  settle();
  TEST_ASSERT_EQUAL(0, Ledc.duty);
}

TEST_CASE("The built-in LED sleeps dark with its timer paused, and wakes for a pattern", "[led][mono]")
{
  Ledc = {};
  {
    MonoLedDriver led(GPIO_NUM_4, 40);
    led.SetPattern(kOn);
    settle();
    Ledc.failStops = 1;
    led.Sleep();
    settle();
    TEST_ASSERT_EQUAL(40, Ledc.duty);  // Still lit, so not at rest
    TEST_ASSERT_FALSE(Ledc.paused);
    settle(150);
    TEST_ASSERT_EQUAL(0, Ledc.duty);
    TEST_ASSERT_TRUE(Ledc.paused);
    const int updates = Ledc.updates;
    settle(150);
    TEST_ASSERT_EQUAL(updates, Ledc.updates);

    Ledc.failResumes = 1;
    Ledc.failUpdates = 1;
    led.SetPattern(kOn);
    settle(300);
    TEST_ASSERT_FALSE(Ledc.paused);
    TEST_ASSERT_EQUAL(40, Ledc.duty);

    led.Sleep();
    settle();
  }
  TEST_ASSERT_FALSE(Ledc.paused);  // The timer is left as it was
  TEST_ASSERT_EQUAL(0, Ledc.duty);
}
