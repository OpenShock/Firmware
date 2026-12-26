// RateLimiter against a fake clock.
#include "unity.h"

#include <freertos/FreeRTOS.h>

#include "host_fakes.h"
#include "RateLimiter.h"

using namespace OpenShock;

TEST_CASE("RateLimiter without limits lets everything through", "[ratelimiter]")
{
  HostFake::Reset();
  RateLimiter limiter;
  for (int i = 0; i < 100; i++) TEST_ASSERT_TRUE(limiter.tryRequest());
}

TEST_CASE("RateLimiter reopens once the oldest request leaves the window", "[ratelimiter]")
{
  HostFake::Reset();
  RateLimiter limiter;
  limiter.addLimit(1000, 2);

  TEST_ASSERT_TRUE(limiter.tryRequest());
  HostFake::Now += 400;
  TEST_ASSERT_TRUE(limiter.tryRequest());
  TEST_ASSERT_FALSE(limiter.tryRequest());

  HostFake::Now += 600;  // The first request is exactly at the window start, which still counts
  TEST_ASSERT_FALSE(limiter.tryRequest());
  HostFake::Now += 1;
  TEST_ASSERT_TRUE(limiter.tryRequest());
  TEST_ASSERT_FALSE(limiter.tryRequest());
  TEST_ASSERT_EQUAL_INT(0, HostFake::HeldMutexes());
}

TEST_CASE("RateLimiter enforces every limit, whatever order they were added in", "[ratelimiter]")
{
  HostFake::Reset();
  RateLimiter limiter;
  limiter.addLimit(10'000, 3);
  limiter.addLimit(1000, 2);

  TEST_ASSERT_TRUE(limiter.tryRequest());
  TEST_ASSERT_TRUE(limiter.tryRequest());
  TEST_ASSERT_FALSE(limiter.tryRequest());  // 2 per second

  HostFake::Now += 1001;
  TEST_ASSERT_TRUE(limiter.tryRequest());
  HostFake::Now += 1001;
  TEST_ASSERT_FALSE(limiter.tryRequest());  // 3 per 10 seconds

  HostFake::Now += 8000;
  TEST_ASSERT_TRUE(limiter.tryRequest());
}

TEST_CASE("RateLimiter ignores a limit of zero requests", "[ratelimiter]")
{
  HostFake::Reset();
  RateLimiter limiter;
  limiter.addLimit(1000, 0);
  TEST_ASSERT_TRUE(limiter.tryRequest());

  // The limits next to it still apply.
  limiter.clearRequests();
  limiter.addLimit(1000, 1);
  limiter.addLimit(5000, 0);
  TEST_ASSERT_TRUE(limiter.tryRequest());
  TEST_ASSERT_FALSE(limiter.tryRequest());
}

TEST_CASE("RateLimiter blockFor holds requests back and never shortens a wait", "[ratelimiter]")
{
  HostFake::Reset();
  RateLimiter limiter;
  limiter.addLimit(1000, 10);
  limiter.blockFor(5000);
  limiter.blockFor(100);

  HostFake::Now += 4999;
  TEST_ASSERT_FALSE(limiter.tryRequest());
  HostFake::Now += 1;
  TEST_ASSERT_TRUE(limiter.tryRequest());

  limiter.blockFor(5000);
  limiter.clearRequests();
  TEST_ASSERT_TRUE(limiter.tryRequest());

  limiter.blockFor(5000);
  limiter.clearLimits();
  TEST_ASSERT_TRUE(limiter.tryRequest());
}
