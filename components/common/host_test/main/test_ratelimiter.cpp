#include "unity.h"

#include <freertos/FreeRTOS.h>

#include "RateLimiter.h"

#include "fakes.h"

using namespace OpenShock;

TEST_CASE("RateLimiter allows `count` requests per window", "[common][ratelimiter]")
{
  RateLimiter limiter;
  TEST_ASSERT_TRUE(limiter.tryRequest());  // No limits yet
  TEST_ASSERT_TRUE(limiter.addLimit(1000, 2));

  TEST_ASSERT_TRUE(limiter.tryRequest());
  CommonFake::Now += 100;
  TEST_ASSERT_TRUE(limiter.tryRequest());
  TEST_ASSERT_FALSE(limiter.tryRequest());

  CommonFake::Now += 899;  // 1 ms before the first one leaves the window
  TEST_ASSERT_FALSE(limiter.tryRequest());
  CommonFake::Now += 2;
  TEST_ASSERT_TRUE(limiter.tryRequest());
  TEST_ASSERT_FALSE(limiter.tryRequest());
}

TEST_CASE("RateLimiter applies the longest limit too", "[common][ratelimiter]")
{
  RateLimiter limiter;
  TEST_ASSERT_TRUE(limiter.addLimit(10'000, 3));  // Out of order on purpose
  TEST_ASSERT_TRUE(limiter.addLimit(1000, 1));

  for (int i = 0; i < 3; i++) {
    TEST_ASSERT_TRUE(limiter.tryRequest());
    CommonFake::Now += 1001;
  }
  TEST_ASSERT_FALSE(limiter.tryRequest());
  CommonFake::Now += 10'000;
  TEST_ASSERT_TRUE(limiter.tryRequest());
}

TEST_CASE("RateLimiter rejects a limit of zero requests", "[common][ratelimiter]")
{
  RateLimiter limiter;
  TEST_ASSERT_FALSE(limiter.addLimit(1000, 0));
  TEST_ASSERT_TRUE(limiter.tryRequest());  // Used to read the front of an empty deque

  // The limits already there still apply
  TEST_ASSERT_TRUE(limiter.addLimit(1000, 1));
  TEST_ASSERT_FALSE(limiter.addLimit(5000, 0));
  TEST_ASSERT_TRUE(limiter.tryRequest());
  TEST_ASSERT_FALSE(limiter.tryRequest());
}

TEST_CASE("RateLimiter blockFor holds requests off, clearRequests lets them through again", "[common][ratelimiter]")
{
  RateLimiter limiter;
  TEST_ASSERT_TRUE(limiter.addLimit(1000, 5));
  limiter.blockFor(3000);
  limiter.blockFor(10);  // Never shortens
  CommonFake::Now += 2999;
  TEST_ASSERT_FALSE(limiter.tryRequest());
  CommonFake::Now += 1;
  TEST_ASSERT_TRUE(limiter.tryRequest());

  limiter.blockFor(3000);
  limiter.clearRequests();
  TEST_ASSERT_TRUE(limiter.tryRequest());
}
