// ManagedTask, TaskUtils' exit handshake and RetiredList, on the coroutine tasks of host_fakes.cpp.
#include "unity.h"

#include <freertos/FreeRTOS.h>

#include "host_fakes.h"
#include "util/ManagedTask.h"
#include "util/RetiredList.h"

#include <memory>
#include <utility>

using namespace OpenShock;

namespace {
  constexpr uint32_t kStack = 4096;

  struct SetOnDestroy {
    bool* flag;
    ~SetOnDestroy() { *flag = true; }
  };

  struct Reentrant {
    RetiredList<Reentrant>* list;
    std::shared_ptr<Reentrant> child;
    ~Reentrant() { list->retire(std::move(child)); }
  };
}  // namespace

TEST_CASE("ManagedTask stop wakes the body and waits for it to exit", "[managedtask]")
{
  HostFake::Reset();
  ManagedTask task("Test", "worker");
  int wakes       = 0;
  bool localsGone = false;
  const auto body = [&] {
    SetOnDestroy local {&localsGone};
    while (!task.stopRequested()) {
      if (TaskUtils::WaitForNotify(portMAX_DELAY) != 0) wakes++;
    }
  };

  TEST_ASSERT_FALSE(task.running());
  TEST_ASSERT_TRUE(task.start("worker", kStack, 1, -1, body));
  TEST_ASSERT_TRUE(task.running());
  TEST_ASSERT_TRUE(task.start("worker", kStack, 1, -1, body));  // Already running: no second task
  TEST_ASSERT_EQUAL_size_t(1, HostFake::LiveTasks());

  HostFake::RunTasks();
  TEST_ASSERT_EQUAL_INT(0, wakes);
  task.notify();
  HostFake::RunTasks();
  TEST_ASSERT_EQUAL_INT(1, wakes);

  task.stop();
  TEST_ASSERT_EQUAL_INT(2, wakes);
  TEST_ASSERT_TRUE(localsGone);
  TEST_ASSERT_FALSE(task.running());
  TEST_ASSERT_EQUAL_size_t(0, HostFake::LiveTasks());

  // There is no task left to touch.
  task.notify();
  task.stop();
  TEST_ASSERT_FALSE(HostFake::TaskTouchedDead);
  TEST_ASSERT_EQUAL_INT(0, HostFake::HeldMutexes());
}

TEST_CASE("ManagedTask keeps a task whose body returned early alive until stop", "[managedtask]")
{
  HostFake::Reset();
  ManagedTask task("Test", "worker");
  bool ran = false;
  TEST_ASSERT_TRUE(task.start("worker", kStack, 1, -1, [&] { ran = true; }));
  for (int i = 0; i < 5; i++) HostFake::RunTasks();

  // Its handle is still in use, so it must not have deleted itself.
  TEST_ASSERT_TRUE(ran);
  TEST_ASSERT_TRUE(task.running());
  TEST_ASSERT_EQUAL_size_t(1, HostFake::LiveTasks());
  task.notify();

  task.stop();
  TEST_ASSERT_EQUAL_size_t(0, HostFake::LiveTasks());
  TEST_ASSERT_FALSE(HostFake::TaskTouchedDead);
}

TEST_CASE("ManagedTask holds off its exit until stop's wake is done with the handle", "[managedtask]")
{
  HostFake::Reset();
  ManagedTask task("Test", "worker");
  TEST_ASSERT_TRUE(task.start("worker", kStack, 1, -1, [&] {
    while (!task.stopRequested()) TaskUtils::WaitForNotify(1);
  }));

  std::size_t liveDuringWake = 0;
  task.stop([&] {
    // The task sees the request and finishes its body before the wake is over.
    for (int i = 0; i < 3; i++) HostFake::RunTasks();
    liveDuringWake = HostFake::LiveTasks();
  });
  TEST_ASSERT_EQUAL_size_t(1, liveDuringWake);
  TEST_ASSERT_EQUAL_size_t(0, HostFake::LiveTasks());
}

TEST_CASE("ManagedTask waits past the timeout for a slow body", "[managedtask]")
{
  HostFake::Reset();
  ManagedTask task("Test", "worker");
  bool finished = false;
  TEST_ASSERT_TRUE(task.start("worker", kStack, 1, -1, [&] {
    while (!task.stopRequested()) TaskUtils::WaitForNotify(portMAX_DELAY);
    for (int i = 0; i < 20; i++) vTaskDelay(1);
    finished = true;
  }));
  HostFake::RunTasks();
  task.stop(pdMS_TO_TICKS(20));
  TEST_ASSERT_TRUE(finished);
}

TEST_CASE("ManagedTask can start after a failed start, and again after a stop", "[managedtask]")
{
  HostFake::Reset();
  auto held = std::make_shared<int>(0);
  int runs  = 0;
  ManagedTask task("Test", "worker");

  HostFake::FailTaskCreate = true;
  TEST_ASSERT_FALSE(task.start("worker", kStack, 1, -1, [&runs, held] { runs++; }));
  TEST_ASSERT_FALSE(task.running());
  TEST_ASSERT_EQUAL_INT(1, held.use_count());  // The body was let go
  HostFake::FailTaskCreate = false;

  for (int i = 1; i <= 2; i++) {
    bool stopSeen = true;
    TEST_ASSERT_TRUE(task.start("worker", kStack, 1, -1, [&, held] {
      stopSeen = task.stopRequested();
      runs++;
    }));
    HostFake::RunTasks();
    task.stop();
    TEST_ASSERT_FALSE(stopSeen);  // The last stop's request does not carry over
    TEST_ASSERT_EQUAL_INT(i, runs);
    TEST_ASSERT_EQUAL_INT(1, held.use_count());
  }
}

TEST_CASE("RetiredList destroys an object only once nobody else holds it", "[retiredlist]")
{
  HostFake::Reset();
  bool goneA = false;
  bool goneB = false;
  RetiredList<SetOnDestroy> list;
  TEST_ASSERT_TRUE(list.reap());

  auto a     = std::make_shared<SetOnDestroy>(&goneA);
  auto b     = std::make_shared<SetOnDestroy>(&goneB);
  auto userA = a;
  list.retire(std::move(a));
  list.retire(std::move(b));
  list.retire(nullptr);
  TEST_ASSERT_FALSE(goneB);

  TEST_ASSERT_FALSE(list.reap());
  TEST_ASSERT_FALSE(goneA);
  TEST_ASSERT_TRUE(goneB);

  userA.reset();
  TEST_ASSERT_FALSE(goneA);  // Dropping the last outside copy destroys nothing there
  TEST_ASSERT_TRUE(list.reap());
  TEST_ASSERT_TRUE(goneA);
}

TEST_CASE("RetiredList runs destructors outside its lock", "[retiredlist]")
{
  HostFake::Reset();
  RetiredList<Reentrant> list;
  auto child = std::make_shared<Reentrant>(&list, nullptr);
  list.retire(std::make_shared<Reentrant>(&list, std::move(child)));
  list.reap();  // The destructor retires the child, which would deadlock under the lock
  TEST_ASSERT_TRUE(list.reap());
  TEST_ASSERT_EQUAL_INT(0, HostFake::HeldMutexes());
}
