#include "unity.h"

#include "UploadSchedule.h"

using namespace OpenShock::Diagnostics;

TEST_CASE("UploadSchedule doubles the wait after each failure up to an hour", "[upload_schedule]")
{
  UploadSchedule schedule;
  int64_t now = 5000;
  TEST_ASSERT_TRUE(schedule.MayAttempt(now, false));

  for (int64_t minutes : {1, 2, 4, 8, 16, 32, 60, 60, 60}) {
    schedule.Failed(now);
    int64_t wait = minutes * 60 * 1000;
    TEST_ASSERT_FALSE(schedule.MayAttempt(now + wait - 1, false));
    TEST_ASSERT_TRUE(schedule.MayAttempt(now + wait - 1, true));  // On request
    TEST_ASSERT_TRUE(schedule.MayAttempt(now + wait, false));
    now += wait;
  }

  schedule.Succeeded(now);
  TEST_ASSERT_TRUE(schedule.MayAttempt(now, false));
  TEST_ASSERT_FALSE(schedule.MayUploadLogs(now + UploadSchedule::kLogIntervalMs - 1, false));
  TEST_ASSERT_TRUE(schedule.MayUploadLogs(now + UploadSchedule::kLogIntervalMs, false));

  schedule.Failed(now);  // Starts over at a minute
  TEST_ASSERT_TRUE(schedule.MayAttempt(now + UploadSchedule::kMinRetryMs, false));
}
