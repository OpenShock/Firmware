// VisualStateManager against recording LED drivers, on the test board that has both a plain and an RGB LED.
#include "unity.h"

#include "enums/GatewayClientState.h"
#include "estop/EStopState.h"
#include "events/Events.h"
#include "host_fakes.h"
#include "led_drivers/MonoLedDriver.h"
#include "led_drivers/RgbLedDriver.h"
#include "visual/VisualStateManager.h"

#include <esp_netif.h>
#include <esp_wifi.h>

#include <cstdint>

using namespace OpenShock;

static auto& mono()
{
  return *FakeLedDriver<MonoLedState>::Instance;
}
static auto& rgb()
{
  return *FakeLedDriver<RgbLedState>::Instance;
}

static void setEStop(EStopState state)
{
  HostFake::Dispatch(OPENSHOCK_EVENTS, OPENSHOCK_EVENT_ESTOP_STATE_CHANGED, &state);
}
static void setGateway(GatewayClientState state)
{
  HostFake::Dispatch(OPENSHOCK_EVENTS, OPENSHOCK_EVENT_GATEWAY_CLIENT_STATE_CHANGED, &state);
}

static void resetVisualState()
{
  HostFake::Reset();

  static bool initialized = false;
  if (!initialized) {
    TEST_ASSERT_TRUE(VisualStateManager::Init());
    initialized = true;
  }

  setEStop(EStopState::Idle);
  setGateway(GatewayClientState::Disconnected);
  HostFake::Dispatch(WIFI_EVENT, WIFI_EVENT_STA_STOP, nullptr);
  HostFake::Dispatch(IP_EVENT, IP_EVENT_ETH_LOST_IP, nullptr);
}

// The E-Stopped pattern: 500 ms on, 500 ms off, red on the RGB LED, both at their normal brightness
static void assertShowsEStop()
{
  TEST_ASSERT_EQUAL(2, mono().pattern.size());
  TEST_ASSERT_TRUE(mono().pattern[0].level);
  TEST_ASSERT_EQUAL(500, mono().pattern[0].duration);
  TEST_ASSERT_FALSE(mono().pattern[1].level);
  TEST_ASSERT_EQUAL(255, mono().brightness);

  TEST_ASSERT_EQUAL(2, rgb().pattern.size());
  TEST_ASSERT_EQUAL(255, rgb().pattern[0].red);
  TEST_ASSERT_EQUAL(500, rgb().pattern[0].duration);
  TEST_ASSERT_EQUAL(20, rgb().brightness);
}

static bool monoSolidOn()
{
  return mono().pattern.size() == 1 && mono().pattern[0].level;
}

TEST_CASE("VisualState shows the E-Stop on both LEDs", "[device_control][visual][estop]")
{
  resetVisualState();
  TEST_ASSERT_EQUAL(1, mono().pattern.size());  // Otherwise the RGB LED has the pattern and the other one is dark
  TEST_ASSERT_FALSE(mono().pattern[0].level);

  setEStop(EStopState::Active);
  assertShowsEStop();

  setEStop(EStopState::Idle);
  TEST_ASSERT_EQUAL(1, mono().pattern.size());
}

TEST_CASE("VisualState E-Stop ends the LED test at any point and shows at once", "[device_control][visual][estop]")
{
  // In the mono sweep, the pause after it, the RGB colors, the RGB sweep and the state patterns
  for (int64_t tripAfterMs : {200, 2'500, 4'000, 8'000, 13'500, 18'000, 27'000}) {
    resetVisualState();
    const int64_t start = HostFake::Now;
    int64_t trippedAt   = 0;
    HostFake::OnDelay   = [&] {
      if (trippedAt == 0 && HostFake::Now - start >= tripAfterMs) {
        trippedAt = HostFake::Now;
        setEStop(EStopState::Active);
        assertShowsEStop();
      }
    };
    VisualStateManager::RunLedTest();

    TEST_ASSERT_TRUE(trippedAt != 0);
    TEST_ASSERT_TRUE(HostFake::Now - trippedAt <= 100);
    assertShowsEStop();
  }
}

TEST_CASE("VisualState LED test doesn't touch the LEDs during an E-Stop, and runs to the end without one", "[device_control][visual][estop]")
{
  resetVisualState();
  setEStop(EStopState::Active);
  VisualStateManager::RunLedTest();
  TEST_ASSERT_EQUAL(0, HostFake::TaskDelays);
  assertShowsEStop();

  setEStop(EStopState::Idle);
  const auto live     = rgb().pattern.size();
  const int64_t start = HostFake::Now;
  VisualStateManager::RunLedTest();
  TEST_ASSERT_TRUE(HostFake::Now - start > 20'000);
  TEST_ASSERT_EQUAL(live, rgb().pattern.size());
  TEST_ASSERT_EQUAL(20, rgb().brightness);
  TEST_ASSERT_EQUAL(255, mono().brightness);
}

TEST_CASE("VisualState losing WiFi doesn't hide an uplink on another interface", "[device_control][visual]")
{
  resetVisualState();
  HostFake::Dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, nullptr);
  HostFake::Dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, nullptr);
  setGateway(GatewayClientState::Connected);
  TEST_ASSERT_TRUE(monoSolidOn());

  HostFake::Dispatch(IP_EVENT, IP_EVENT_ETH_GOT_IP, nullptr);
  TEST_ASSERT_TRUE(monoSolidOn());
  HostFake::Dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, nullptr);
  TEST_ASSERT_TRUE(monoSolidOn());
  HostFake::Dispatch(WIFI_EVENT, WIFI_EVENT_STA_STOP, nullptr);
  TEST_ASSERT_TRUE(monoSolidOn());

  // With no interface left it does show
  HostFake::Dispatch(IP_EVENT, IP_EVENT_ETH_LOST_IP, nullptr);
  TEST_ASSERT_FALSE(monoSolidOn());
}

TEST_CASE("VisualState WiFi's own IP goes with the connection, IPv6 included", "[device_control][visual]")
{
  resetVisualState();
  const auto disconnected = rgb().pattern.size();

  HostFake::Dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, nullptr);
  ip_event_got_ip6_t event = {.esp_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")};
  HostFake::Dispatch(IP_EVENT, IP_EVENT_GOT_IP6, &event);
  TEST_ASSERT_NOT_EQUAL(disconnected, rgb().pattern.size());

  HostFake::Dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, nullptr);
  TEST_ASSERT_EQUAL(disconnected, rgb().pattern.size());

  // The hub's own access point is no uplink
  event.esp_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  HostFake::Dispatch(IP_EVENT, IP_EVENT_GOT_IP6, &event);
  TEST_ASSERT_EQUAL(disconnected, rgb().pattern.size());
}
