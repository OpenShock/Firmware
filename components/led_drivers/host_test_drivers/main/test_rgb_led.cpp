#include <freertos/FreeRTOS.h>

#include "BoardDescriptor.h"
#include "fake_hardware.h"
#include "led_drivers/RgbLedDriver.h"
#include "TestBoard.h"
#include "unity.h"

#include <freertos/task.h>

#include <cstdlib>

using namespace OpenShock;
using Shown = FakeWs2812b::Shown;

namespace {
  // Writes to the LED straight away, for the timing the pattern task leaves to chance. That task waits for a pattern
  // meanwhile, and these never give it one.
  struct DirectLed : RgbLedDriver {
    using RgbLedDriver::apply;
    using RgbLedDriver::enterSleep;
    using RgbLedDriver::exitSleep;
    using RgbLedDriver::RgbLedDriver;
    bool show(uint16_t red, uint16_t green, uint16_t blue) { return apply({red, green, blue, 0}); }
  };
}  // namespace

static void settle(int ms = 50)
{
  vTaskDelay(pdMS_TO_TICKS(ms));
}

TEST_CASE("The RGB LED plays a pattern at its brightness, then sleeps black", "[led][rgb]")
{
  Ws2812b = {};
  {
    RgbLedDriver led(GPIO_NUM_4, 65535);
    TEST_ASSERT_TRUE(led.IsValid());
    const RgbLedDriver::RGBState pattern[] = {
      {255, 10, 0, 200},
      {  0,  0, 7, 200}
    };
    led.SetPattern(pattern);
    settle(100);
    TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {40, 1020, 0}));  // Green, red, blue
    settle(200);
    TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {0, 0, 28}));
    settle(200);
    TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {40, 1020, 0}));

    led.SetBrightness16(5140);  // The default: 20 of 255
    const RgbLedDriver::RGBState white[] = {
      {255, 255, 255, 100'000}
    };
    led.SetPattern(white);
    settle();
    TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {80, 80, 80}));

    led.Sleep();
    settle();
    TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {0, 0, 0}));
    TEST_ASSERT_FALSE(Ws2812b.enabled);
    const int transmits = Ws2812b.transmits;
    settle(200);
    TEST_ASSERT_EQUAL(transmits, Ws2812b.transmits);

    led.SetPattern(white);
    settle();
    TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {80, 80, 80}));
  }
  TEST_ASSERT_FALSE(Ws2812b.exists);
}

TEST_CASE("The RGB LED shows a color that follows another at once", "[led][rgb]")
{
  Ws2812b = {};
  DirectLed led(GPIO_NUM_4, 65535);
  TEST_ASSERT_TRUE(led.show(65535, 0, 0));
  TEST_ASSERT_TRUE(led.show(0, 65535, 0));
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {1020, 0, 0}));

  TEST_ASSERT_TRUE(led.enterSleep());
  TEST_ASSERT_TRUE(led.exitSleep());
  TEST_ASSERT_TRUE(led.show(0, 0, 65535));
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {0, 0, 1020}));

  // Into, between and out of dithered (looped) colors
  TEST_ASSERT_TRUE(led.show(100, 0, 0));
  TEST_ASSERT_TRUE(Ws2812b.looping);
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {0, 2, 0}));
  TEST_ASSERT_TRUE(led.show(0, 100, 0));
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {2, 0, 0}));
  TEST_ASSERT_TRUE(led.show(65535, 65535, 0));
  TEST_ASSERT_FALSE(Ws2812b.looping);
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {1020, 1020, 0}));
}

TEST_CASE("A loop retains its frame data until stopped, including on sleep", "[led][rgb]")
{
  Ws2812b = {};
  DirectLed led(GPIO_NUM_4, 65535);
  TEST_ASSERT_TRUE(led.show(100, 0, 0));
  TEST_ASSERT_TRUE(led.show(0, 100, 0));
  TEST_ASSERT_TRUE(led.enterSleep());
  TEST_ASSERT_FALSE(Ws2812b.bufferChanged);
}

TEST_CASE("A timed-out frame stays intact until a failed abort is retried", "[led][rgb]")
{
  Ws2812b = {};
  DirectLed led(GPIO_NUM_4, 65535);
  Ws2812b.failWaits    = 1;
  Ws2812b.failDisables = 1;
  TEST_ASSERT_FALSE(led.show(65535, 0, 0));
  TEST_ASSERT_TRUE(led.show(0, 65535, 0));
  TEST_ASSERT_FALSE(Ws2812b.bufferChanged);
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {1020, 0, 0}));
}

TEST_CASE("Re-enabling after an interrupted loop still needs a latch before sleep", "[led][rgb]")
{
  Ws2812b = {};
  DirectLed led(GPIO_NUM_4, 65535);
  TEST_ASSERT_TRUE(led.show(100, 0, 0));
  Ws2812b.failEnables = 1;
  TEST_ASSERT_FALSE(led.enterSleep());
  TEST_ASSERT_FALSE(Ws2812b.enabled);
  const int sent = Ws2812b.transmits;
  TEST_ASSERT_TRUE(led.enterSleep());
  TEST_ASSERT_EQUAL(sent + 2, Ws2812b.transmits);  // Latch, then black
  TEST_ASSERT_FALSE(Ws2812b.enabled);
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {0, 0, 0}));
}

TEST_CASE("A timed-out latch is recovered before the next color", "[led][rgb]")
{
  Ws2812b = {};
  DirectLed led(GPIO_NUM_4, 65535);
  TEST_ASSERT_TRUE(led.show(100, 0, 0));
  Ws2812b.failWaits = 1;
  TEST_ASSERT_FALSE(led.show(0, 65535, 0));
  TEST_ASSERT_TRUE(led.show(0, 0, 65535));
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {0, 0, 1020}));
}

TEST_CASE("The RGB LED's output rises with the brightness, in steps of 10 bits", "[led][rgb]")
{
  Ws2812b = {};
  DirectLed led(GPIO_NUM_4, 0);
  uint32_t last = 0;
  for (uint32_t brightness = 0; brightness <= 65535; brightness += 257 / 4) {
    led.SetBrightness16(static_cast<uint16_t>(brightness));
    TEST_ASSERT_TRUE(led.show(65535, 65535, 65535));
    const uint32_t level = Ws2812b.shown().first;
    TEST_ASSERT_UINT32_WITHIN(1, brightness * 1020 / 65535, level);
    TEST_ASSERT_GREATER_OR_EQUAL(last, level);
    TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {level, level, level}));
    last = level;
  }
  led.SetBrightness16(65535);
  TEST_ASSERT_TRUE(led.show(65535, 65535, 65535));
  TEST_ASSERT_EQUAL(1020, Ws2812b.shown().first);
}

TEST_CASE("Without the RMT memory to dither, the RGB LED rounds to 8 bits", "[led][rgb]")
{
  Ws2812b                 = {};
  Ws2812b.maxBlockSymbols = 64;
  DirectLed led(GPIO_NUM_4, 65535);
  TEST_ASSERT_TRUE(led.IsValid());
  TEST_ASSERT_TRUE(led.show(257 * 10 + 50, 257 * 10 + 200, 65535));
  TEST_ASSERT_FALSE(Ws2812b.looping);
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {44, 40, 1020}));
  TEST_ASSERT_TRUE(led.show(257 * 10 + 128, 257 * 10 + 129, 128));
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {44, 40, 0}));
}

TEST_CASE("A board can have its RGB LED take red first", "[led][rgb]")
{
  Ws2812b              = {};
  BoardDescriptor desc = Board::Get();
  desc.flags |= OPENSHOCK_BOARD_FLAG_LED_SWAP_RG;
  HostTest::ScopedBoard board(desc);
  DirectLed led(GPIO_NUM_4, 65535);
  TEST_ASSERT_TRUE(led.show(65535, 0, 257));
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {1020, 0, 4}));
}

TEST_CASE("A frame the RGB LED did not get is sent again", "[led][rgb]")
{
  Ws2812b = {};
  RgbLedDriver led(GPIO_NUM_4, 65535);
  const RgbLedDriver::RGBState red[] = {
    {255, 0, 0, 100'000}
  };
  const RgbLedDriver::RGBState green[] = {
    {0, 255, 0, 100'000}
  };
  Ws2812b.failTransmits = 1;
  led.SetPattern(red);
  settle(200);
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {0, 1020, 0}));

  Ws2812b.failWaits = 1;
  led.SetPattern(green);
  settle(200);
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {1020, 0, 0}));

  Ws2812b.failTransmits = 1;  // The black frame: it must not rest while lit
  led.Sleep();
  settle(30);
  TEST_ASSERT_TRUE(Ws2812b.enabled);
  settle(200);
  TEST_ASSERT_FALSE(Ws2812b.enabled);
  TEST_ASSERT_TRUE(Ws2812b.shown() == (Shown {0, 0, 0}));
}
