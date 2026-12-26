#include "unity.h"

#include "captiveportal/ManagerPolicy.h"

using namespace OpenShock::CaptivePortal;

static constexpr int64_t kSecond    = 1'000'000;
static constexpr int64_t kAutoClose = 300 * kSecond;

static PortalInputs online()
{
  return {.now = 0, .connected = true, .rfReady = true, .configured = true, .running = false, .hasClients = false, .canStart = true};
}

// Ticks every 500 ms for `seconds`, carrying out the actions, and returns how often the portal opened or closed
static int run(PortalPolicy& policy, PortalInputs& in, int seconds)
{
  int changes = 0;
  for (int i = 0; i < seconds * 2; ++i, in.now += kSecond / 2) {
    PortalAction action = policy.Tick(in, kAutoClose);
    if (action != PortalAction::None) {
      in.running = action == PortalAction::Open;
      ++changes;
    }
  }
  return changes;
}

TEST_CASE("Without a working RF pin the portal stays open until there is one", "[portal][policy]")
{
  PortalPolicy policy;
  PortalInputs in = online();
  in.rfReady      = false;
  TEST_ASSERT_EQUAL(1, run(policy, in, 1));
  TEST_ASSERT_TRUE(in.running);

  policy.closeWhenOnline = true;  // The user finishes setup
  TEST_ASSERT_EQUAL(0, run(policy, in, 600));

  in.rfReady = true;
  TEST_ASSERT_TRUE(policy.Tick(in, kAutoClose) == PortalAction::CloseSetupDone);
  in.running = false;
  TEST_ASSERT_EQUAL(0, run(policy, in, 600));
}

TEST_CASE("An idle portal closes once, and a client keeps it open", "[portal][policy]")
{
  PortalPolicy policy;
  PortalInputs in = online();
  in.running      = true;
  in.hasClients   = true;
  TEST_ASSERT_EQUAL(0, run(policy, in, 600));
  in.hasClients = false;
  TEST_ASSERT_EQUAL(0, run(policy, in, 299));
  TEST_ASSERT_EQUAL(1, run(policy, in, 600));
  TEST_ASSERT_FALSE(in.running);
}

TEST_CASE("Always-enabled and a missing RF pin don't wait for the startup grace period", "[portal][policy]")
{
  PortalInputs in = online();
  in.connected    = false;

  PortalPolicy always;
  always.alwaysEnabled   = true;
  always.startupGraceEnd = 30 * kSecond;
  TEST_ASSERT_TRUE(always.Tick(in, kAutoClose) == PortalAction::Open);

  PortalPolicy noRf;
  noRf.startupGraceEnd = 30 * kSecond;
  in.rfReady           = false;
  TEST_ASSERT_TRUE(noRf.Tick(in, kAutoClose) == PortalAction::Open);
}

TEST_CASE("The grace period holds back a hub without a network until it ends", "[portal][policy]")
{
  PortalPolicy policy;
  policy.startupGraceEnd = 30 * kSecond;
  PortalInputs in        = online();
  in.connected           = false;
  in.configured          = false;
  TEST_ASSERT_EQUAL(0, run(policy, in, 30));
  TEST_ASSERT_TRUE(policy.Tick(in, kAutoClose) == PortalAction::Open);
}

TEST_CASE("The portal does not start while an old instance holds its ports", "[portal][policy]")
{
  PortalPolicy policy;
  policy.alwaysEnabled = true;
  PortalInputs in      = online();
  in.canStart          = false;
  TEST_ASSERT_TRUE(policy.Tick(in, kAutoClose) == PortalAction::None);
  in.canStart = true;
  TEST_ASSERT_TRUE(policy.Tick(in, kAutoClose) == PortalAction::Open);
}

TEST_CASE("The latest force-close request wins and only its own answer counts", "[portal][policy]")
{
  ForceCloseGate gate;
  TEST_ASSERT_FALSE(gate.current().closed);

  uint32_t first = gate.requestClose();
  TEST_ASSERT_FALSE(gate.acknowledged(first));
  gate.acknowledge(gate.current().ticket);
  TEST_ASSERT_TRUE(gate.acknowledged(first));

  // Released and closed again before the manager runs
  gate.release();
  uint32_t second = gate.requestClose();
  TEST_ASSERT_TRUE(gate.current().closed);
  TEST_ASSERT_FALSE(gate.acknowledged(second));
  gate.acknowledge(gate.current().ticket);
  TEST_ASSERT_TRUE(gate.acknowledged(second));

  gate.release();
  TEST_ASSERT_FALSE(gate.current().closed);
}

TEST_CASE("A failed save is retried with growing delays", "[portal][policy]")
{
  SaveRetry retry;
  TEST_ASSERT_FALSE(retry.due(0));
  retry.request(0);
  TEST_ASSERT_TRUE(retry.due(0));
  retry.finished(false, 0);
  TEST_ASSERT_FALSE(retry.due(SaveRetry::kMinDelay - 1));
  TEST_ASSERT_TRUE(retry.due(SaveRetry::kMinDelay));
  retry.finished(false, SaveRetry::kMinDelay);
  TEST_ASSERT_FALSE(retry.due(SaveRetry::kMinDelay * 3 - 1));
  TEST_ASSERT_TRUE(retry.due(SaveRetry::kMinDelay * 3));
  retry.finished(true, SaveRetry::kMinDelay * 3);
  TEST_ASSERT_FALSE(retry.due(SaveRetry::kMaxDelay * 10));
}
