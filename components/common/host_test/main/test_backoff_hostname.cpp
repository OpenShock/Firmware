// Backoff and HostnameUtils: pure helpers, no fakes needed.
#include "unity.h"

#include "util/Backoff.h"
#include "util/HostnameUtils.h"

using namespace OpenShock;

TEST_CASE("Backoff doubles up to its maximum and resets", "[backoff]")
{
  Backoff backoff(100, 350);
  TEST_ASSERT_TRUE(backoff.ready(0));

  int64_t now = 5000;
  for (int64_t delay : {100, 200, 350, 350}) {
    backoff.backOff(now);
    TEST_ASSERT_FALSE(backoff.ready(now + delay - 1));
    TEST_ASSERT_TRUE(backoff.ready(now + delay));
    now += delay;
  }

  backoff.reset();
  TEST_ASSERT_TRUE(backoff.ready(now));
  backoff.backOff(now);
  TEST_ASSERT_TRUE(backoff.ready(now + 100));  // Starts over at the initial delay
}

TEST_CASE("HostnameUtils accepts RFC 1123 labels of up to 32 characters", "[hostname]")
{
  static_assert(HostnameUtils::IsValid("OpenShock"));
  static_assert(HostnameUtils::IsValid("a"));
  static_assert(HostnameUtils::IsValid("0-hub-9"));
  TEST_ASSERT_TRUE(HostnameUtils::IsValid("abcdefghijklmnopqrstuvwxyz012345"));
  TEST_ASSERT_FALSE(HostnameUtils::IsValid("abcdefghijklmnopqrstuvwxyz0123456"));
  for (const char* bad : {"", "-hub", "hub-", "-", "my hub", "hub.local", "hub_1", "h\xC3\xBC"}) {
    TEST_ASSERT_FALSE_MESSAGE(HostnameUtils::IsValid(bad), bad);
  }
}
