// Which networks WiFiManager will join, and when it tries.
#include "unity.h"

#include "wifi/WiFiPolicy.h"

using namespace OpenShock;

TEST_CASE("Security is compared by strength, not by enum order", "[core][wifi]")
{
  using WiFiPolicy::IsAuthModeAcceptable;

  // A mixed WPA/WPA2 network that was switched to WPA2 only got stronger, although its enum value went down
  TEST_ASSERT_TRUE(IsAuthModeAcceptable(WIFI_AUTH_WPA2_PSK, WIFI_AUTH_WPA_WPA2_PSK));
  TEST_ASSERT_TRUE(IsAuthModeAcceptable(WIFI_AUTH_WPA_WPA2_PSK, WIFI_AUTH_WPA2_PSK));
  TEST_ASSERT_TRUE(IsAuthModeAcceptable(WIFI_AUTH_WPA3_PSK, WIFI_AUTH_WPA2_WPA3_PSK));
  TEST_ASSERT_TRUE(IsAuthModeAcceptable(WIFI_AUTH_WPA2_WPA3_PSK, WIFI_AUTH_WPA2_PSK));

  TEST_ASSERT_FALSE(IsAuthModeAcceptable(WIFI_AUTH_OPEN, WIFI_AUTH_WPA2_PSK));
  TEST_ASSERT_FALSE(IsAuthModeAcceptable(WIFI_AUTH_WEP, WIFI_AUTH_WPA_PSK));
  TEST_ASSERT_FALSE(IsAuthModeAcceptable(WIFI_AUTH_WPA_PSK, WIFI_AUTH_WPA_WPA2_PSK));
  TEST_ASSERT_FALSE(IsAuthModeAcceptable(WIFI_AUTH_WPA2_PSK, WIFI_AUTH_WPA3_PSK));
  TEST_ASSERT_FALSE(IsAuthModeAcceptable(WIFI_AUTH_OWE, WIFI_AUTH_WPA2_PSK));
  TEST_ASSERT_FALSE(IsAuthModeAcceptable(WIFI_AUTH_OPEN, WIFI_AUTH_OWE));
}

TEST_CASE("A network saved without a known mode accepts anything", "[core][wifi]")
{
  TEST_ASSERT_TRUE(WiFiPolicy::IsAuthModeAcceptable(WIFI_AUTH_OPEN, WIFI_AUTH_MAX));
  TEST_ASSERT_TRUE(WiFiPolicy::IsAuthModeAcceptable(WIFI_AUTH_WPA2_PSK, WIFI_AUTH_MAX));
}

TEST_CASE("Connect backoff doubles up to the cap", "[core][wifi]")
{
  TEST_ASSERT_EQUAL_INT64(2000, WiFiPolicy::ConnectBackoffMs(1, 60'000));
  TEST_ASSERT_EQUAL_INT64(4000, WiFiPolicy::ConnectBackoffMs(2, 60'000));
  TEST_ASSERT_EQUAL_INT64(60'000, WiFiPolicy::ConnectBackoffMs(6, 60'000));
  TEST_ASSERT_EQUAL_INT64(60'000, WiFiPolicy::ConnectBackoffMs(65535, 60'000));
}

TEST_CASE("Hidden networks take turns and are spaced apart", "[core][wifi]")
{
  WiFiPolicy::HiddenConnectSchedule schedule(60'000);
  const uint8_t ids[] = {3, 7};

  TEST_ASSERT_TRUE(schedule.next(ids, 0) == 3);
  TEST_ASSERT_FALSE(schedule.next(ids, 9'999).has_value());
  TEST_ASSERT_TRUE(schedule.next(ids, 10'000) == 7);
  TEST_ASSERT_TRUE(schedule.next(ids, 20'000) == 3);
}

TEST_CASE("A hidden network backs off, and starts over once reset", "[core][wifi]")
{
  WiFiPolicy::HiddenConnectSchedule schedule(60'000);
  const uint8_t ids[] = {3};

  int attempts = 0;
  for (int64_t now = 0; now < 600'000; now += 1000) {
    if (schedule.next(ids, now)) ++attempts;
  }
  // 0 s, 10 s, 20 s, 30 s, 46 s, 78 s, then every 60 s
  TEST_ASSERT_EQUAL(14, attempts);
  TEST_ASSERT_FALSE(schedule.next(ids, 600'000).has_value());

  schedule.reset(3);
  TEST_ASSERT_TRUE(schedule.next(ids, 600'000) == 3);
}

TEST_CASE("No candidates, no attempt", "[core][wifi]")
{
  WiFiPolicy::HiddenConnectSchedule schedule(60'000);
  TEST_ASSERT_FALSE(schedule.next({}, 0).has_value());
  const uint8_t ids[] = {3};
  TEST_ASSERT_TRUE(schedule.next(ids, 0) == 3);  // The empty call did not count
}
