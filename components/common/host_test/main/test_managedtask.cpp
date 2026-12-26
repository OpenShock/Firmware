#include "unity.h"

#include <freertos/FreeRTOS.h>

#include "util/ManagedTask.h"

#include "fakes.h"

using namespace OpenShock;

TEST_CASE("ManagedTask stop() requests, wakes and waits, and the task can start again", "[common][managedtask]")
{
  CommonFake::Notifications = 0;
  ManagedTask task("Test", "test task");
  TEST_ASSERT_FALSE(task.running());
  task.stop();  // Nothing to stop
  TEST_ASSERT_EQUAL(0, CommonFake::Notifications);

  int runs            = 0;
  bool sawStopRequest = false;
  auto body           = [&] {
    runs++;
    sawStopRequest = task.stopRequested();
  };

  // The body runs while stop() waits for it
  CommonFake::OnStop = [] {
    CommonFake::RunTask();
  };
  for (int i = 1; i <= 2; i++) {
    sawStopRequest = false;
    TEST_ASSERT_TRUE(task.start("test", 1024, 1, 1, body));
    TEST_ASSERT_TRUE(task.running());
    TEST_ASSERT_FALSE(task.stopRequested());

    task.stop();
    TEST_ASSERT_FALSE(task.running());
    TEST_ASSERT_TRUE(sawStopRequest);
    TEST_ASSERT_EQUAL(i, runs);
    TEST_ASSERT_EQUAL(i, CommonFake::Notifications);
  }
  CommonFake::OnStop = nullptr;
}

TEST_CASE("ManagedTask body returning early waits until stop() is done with the handle", "[common][managedtask]")
{
  ManagedTask task("Test", "test task");
  TEST_ASSERT_TRUE(task.start("test", 1024, 1, 1, [] { }));

  // The task deletes itself after its body: only once stop() no longer touches the handle
  int waits           = 0;
  bool wakeRan        = false;
  CommonFake::OnDelay = [&] {
    if (++waits == 3) {
      task.stop([&] { wakeRan = true; });
    }
  };
  CommonFake::RunTask();
  CommonFake::OnDelay = nullptr;

  TEST_ASSERT_EQUAL(3, waits);
  TEST_ASSERT_TRUE(wakeRan);
  TEST_ASSERT_FALSE(task.running());
}

TEST_CASE("ManagedTask isn't running after a failed start, and start() is idempotent", "[common][managedtask]")
{
  ManagedTask task("Test", "test task");
  CommonFake::FailTaskCreate = true;
  TEST_ASSERT_FALSE(task.start("test", 1024, 1, 1, [] { }));
  CommonFake::FailTaskCreate = false;
  TEST_ASSERT_FALSE(task.running());

  TEST_ASSERT_TRUE(task.start("test", 1024, 1, 1, [] { }));
  CommonFake::FailTaskCreate = true;
  TEST_ASSERT_TRUE(task.start("test", 1024, 1, 1, [] { }));  // Already running
  CommonFake::FailTaskCreate = false;
}
