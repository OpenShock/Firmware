#include <freertos/FreeRTOS.h>  // Before SimpleMutex.h, which needs it included first

#include "unity.h"

#include "led_drivers/PatternPlayer.h"

#include <atomic>
#include <optional>

using namespace OpenShock;

namespace {
  struct TestState {
    int value;
    uint32_t duration;
  };

  class TestPlayer : public PatternPlayer<TestState> {
  public:
    bool start() { return startTask("TestPlayer", 8192); }
    ~TestPlayer() override { stopTask(); }

    std::atomic<int> shown       = 0;
    std::atomic<int> applies     = 0;
    std::atomic<int> failApplies = 0;
    std::atomic<int> failWakes   = 0;
    std::atomic<int> sleeps      = 0;

  protected:
    bool apply(const TestState& state) override
    {
      ++applies;
      if (failApplies > 0) {
        --failApplies;
        return false;
      }
      shown = state.value;
      return true;
    }
    bool enterSleep() override
    {
      ++sleeps;
      shown = 0;
      return true;
    }
    bool exitSleep() override
    {
      if (failWakes > 0) {
        --failWakes;
        return false;
      }
      return true;
    }
  };

  // Unity can leave the test body via longjmp. Its task needs stable storage until tearDown.
  std::optional<TestPlayer> activePlayer;

  TestPlayer& startPlayer()
  {
    TEST_ASSERT_FALSE(activePlayer.has_value());
    auto& player = activePlayer.emplace();
    TEST_ASSERT_TRUE(player.start());
    return player;
  }

  constexpr TestState kSolid[] = {
    {7, 100'000}
  };
}  // namespace

extern "C" void tearDown(void)
{
  activePlayer.reset();
}

TEST_CASE("A state that did not reach the LED is shown again", "[led][player]")
{
  auto& player       = startPlayer();
  player.failApplies = 2;
  player.SetPattern(kSolid);
  vTaskDelay(pdMS_TO_TICKS(400));
  TEST_ASSERT_EQUAL(7, player.shown);
  TEST_ASSERT_EQUAL(3, player.applies);  // And then left alone
}

TEST_CASE("Hardware that does not wake is tried again before a pattern plays", "[led][player]")
{
  auto& player = startPlayer();
  player.Sleep();
  vTaskDelay(pdMS_TO_TICKS(50));
  TEST_ASSERT_EQUAL(1, player.sleeps);
  player.failWakes = 1;
  player.SetPattern(kSolid);
  vTaskDelay(pdMS_TO_TICKS(50));
  TEST_ASSERT_EQUAL(0, player.applies);
  vTaskDelay(pdMS_TO_TICKS(200));
  TEST_ASSERT_EQUAL(7, player.shown);
}

TEST_CASE("A failing LED does not hold up a new pattern or the shutdown", "[led][player]")
{
  auto& player       = startPlayer();
  player.failApplies = 1'000;
  player.SetPattern(kSolid);
  vTaskDelay(pdMS_TO_TICKS(20));
  constexpr TestState other[] = {
    {8, 100'000}
  };
  player.failApplies = 0;
  player.SetPattern(other);
  vTaskDelay(pdMS_TO_TICKS(20));
  TEST_ASSERT_EQUAL(8, player.shown);
  player.failApplies = 1'000;
  player.SetPattern(kSolid);
}
