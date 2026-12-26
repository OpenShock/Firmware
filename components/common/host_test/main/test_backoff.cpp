#include "unity.h"

#include "util/Backoff.h"

using namespace OpenShock;

TEST_CASE("Backoff doubles up to its maximum and resets", "[common][backoff]")
{
  Backoff backoff(100, 350);
  TEST_ASSERT_TRUE(backoff.ready(0));

  int64_t now = 1000;
  for (int64_t delay : {100, 200, 350, 350}) {
    backoff.backOff(now);
    TEST_ASSERT_FALSE(backoff.ready(now + delay - 1));
    TEST_ASSERT_TRUE(backoff.ready(now + delay));
    now += delay;
  }

  backoff.backOff(now);
  backoff.reset();
  TEST_ASSERT_TRUE(backoff.ready(now));
  backoff.backOff(now);
  TEST_ASSERT_TRUE(backoff.ready(now + 100));
}
