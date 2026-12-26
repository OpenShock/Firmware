#include "unity.h"

#include <freertos/FreeRTOS.h>

#include "util/RetiredList.h"

#include <memory>

using namespace OpenShock;

namespace {
  struct Counted {
    explicit Counted(int& destroyed)
      : destroyed(destroyed)
    {
    }
    ~Counted() { destroyed++; }
    int& destroyed;
  };
}  // namespace

TEST_CASE("RetiredList destroys an object in reap(), once nobody else holds it", "[common][retiredlist]")
{
  int destroyed = 0;
  RetiredList<Counted> list;
  TEST_ASSERT_TRUE(list.reap());
  list.retire(nullptr);
  TEST_ASSERT_TRUE(list.reap());

  auto held = std::make_shared<Counted>(destroyed);
  list.retire(held);
  list.retire(std::make_shared<Counted>(destroyed));
  TEST_ASSERT_EQUAL(0, destroyed);

  TEST_ASSERT_FALSE(list.reap());
  TEST_ASSERT_EQUAL(1, destroyed);

  held.reset();  // The last user letting go doesn't destroy it
  TEST_ASSERT_EQUAL(1, destroyed);
  TEST_ASSERT_TRUE(list.reap());
  TEST_ASSERT_EQUAL(2, destroyed);
}
