#include "unity.h"
#include "wifi/RadioControl.h"

using OpenShock::WiFiManager::Detail::RadioControl;

static void checkStatus(const RadioControl& radio, bool enabled, bool running, bool pending)
{
  const auto status = radio.status();
  TEST_ASSERT_EQUAL(enabled, status.enabled);
  TEST_ASSERT_EQUAL(running, status.running);
  TEST_ASSERT_EQUAL(pending, status.pending);
}

TEST_CASE("wifi false reports completion only after the driver stops", "[wifi]")
{
  RadioControl radio;
  radio.confirm(true);
  TEST_ASSERT_TRUE(radio.canStartPortal());
  TEST_ASSERT_TRUE(radio.request(false));
  checkStatus(radio, false, true, true);
  TEST_ASSERT_TRUE(radio.beginChange(false));
  TEST_ASSERT_FALSE(radio.canStartPortal());
  checkStatus(radio, false, true, true);
  radio.confirm(true);  // Portal still closing or esp_wifi_stop failed.
  checkStatus(radio, false, true, true);
  TEST_ASSERT_TRUE(radio.beginChange(false));
  radio.confirm(false);
  checkStatus(radio, false, false, false);
}

TEST_CASE("reversing a request cannot hide an in-flight driver call", "[wifi]")
{
  RadioControl radio;
  TEST_ASSERT_TRUE(radio.beginChange(true));
  radio.request(false);
  checkStatus(radio, false, false, true);
  radio.confirm(true);
  TEST_ASSERT_TRUE(radio.beginChange(false));
  radio.request(true);
  checkStatus(radio, true, true, true);
  TEST_ASSERT_FALSE(radio.canStartPortal());
  radio.confirm(false);
  checkStatus(radio, true, false, true);
  TEST_ASSERT_TRUE(radio.beginChange(true));
  radio.confirm(true);
  checkStatus(radio, true, true, false);
  TEST_ASSERT_TRUE(radio.canStartPortal());
}

TEST_CASE("a stale start request cannot undo a confirmed shutdown", "[wifi]")
{
  RadioControl radio;
  const auto stale = radio.status();
  radio.request(false);
  checkStatus(radio, false, false, false);
  TEST_ASSERT_FALSE(radio.beginChange(stale.enabled));
  checkStatus(radio, false, false, false);
}

TEST_CASE("an install defers shutdown and releases a pending request", "[wifi]")
{
  RadioControl radio;
  radio.confirm(true);
  TEST_ASSERT_TRUE(radio.tryHold());
  radio.request(false);
  TEST_ASSERT_FALSE(radio.beginChange(false));
  checkStatus(radio, false, true, true);
  radio.release();
  TEST_ASSERT_TRUE(radio.beginChange(false));
  TEST_ASSERT_FALSE(radio.tryHold());
  radio.confirm(false);
  checkStatus(radio, false, false, false);
}

TEST_CASE("an install with WiFi already off leaves it off", "[wifi]")
{
  RadioControl radio;
  radio.request(false);
  TEST_ASSERT_TRUE(radio.tryHold());
  checkStatus(radio, false, false, false);
  radio.release();
  checkStatus(radio, false, false, false);
}

extern "C" int main(void)
{
  UNITY_BEGIN();
  unity_run_all_tests();
  return UNITY_END();
}
