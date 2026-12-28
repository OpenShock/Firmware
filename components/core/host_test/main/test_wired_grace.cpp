// When a hub without saved WiFi networks may keep its setup portal closed because of Ethernet.
#include "unity.h"

#include "captiveportal/WiredGrace.h"

using OpenShock::CaptivePortal::WiredGrace;

static constexpr int64_t kSecond = 1'000'000;
static constexpr int64_t kGrace  = 10 * kSecond;

TEST_CASE("an IP within the grace period keeps a wired hub out of setup", "[wired]")
{
  WiredGrace grace;
  TEST_ASSERT_TRUE(grace.update(true, false, 0, kGrace));
  TEST_ASSERT_TRUE(grace.update(true, false, 3 * kSecond, kGrace));
  TEST_ASSERT_TRUE(grace.update(true, true, 4 * kSecond, kGrace));
  TEST_ASSERT_TRUE(grace.update(true, true, 100 * kSecond, kGrace));
}

TEST_CASE("without a cable the grace period runs out", "[wired]")
{
  WiredGrace grace;
  TEST_ASSERT_TRUE(grace.update(true, false, 0, kGrace));
  TEST_ASSERT_TRUE(grace.update(true, false, kGrace - 1, kGrace));
  TEST_ASSERT_FALSE(grace.update(true, false, kGrace, kGrace));
  TEST_ASSERT_TRUE(grace.update(true, true, 2 * kGrace, kGrace));  // Plugged in later
}

TEST_CASE("each outage gets its own grace period", "[wired]")
{
  WiredGrace grace;
  TEST_ASSERT_TRUE(grace.update(true, true, 0, kGrace));
  TEST_ASSERT_TRUE(grace.update(true, false, 100 * kSecond, kGrace));
  TEST_ASSERT_TRUE(grace.update(true, false, 109 * kSecond, kGrace));
  TEST_ASSERT_TRUE(grace.update(true, true, 109 * kSecond, kGrace));
  TEST_ASSERT_TRUE(grace.update(true, false, 110 * kSecond, kGrace));
  TEST_ASSERT_TRUE(grace.update(true, false, 119 * kSecond, kGrace));
  TEST_ASSERT_FALSE(grace.update(true, false, 120 * kSecond, kGrace));
}

TEST_CASE("a hub whose Ethernet doesn't run is not wired", "[wired]")
{
  WiredGrace grace;
  TEST_ASSERT_FALSE(grace.update(false, false, 0, kGrace));
}
