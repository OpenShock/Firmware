// When the portal opens and closes, and the force-close handshake with OTA.
#include "unity.h"

#include "captiveportal/PortalPolicy.h"

using namespace OpenShock::CaptivePortal;
using Action = PortalPolicy::Action;

static constexpr int64_t kSecond    = 1'000'000;
static constexpr int64_t kAutoClose = 300 * kSecond;

// A hub that is set up, online, and has its portal open with nobody connected
static PortalPolicy::Inputs Online()
{
  return {.alwaysEnabled = false, .rfOk = true, .configured = true, .connected = true, .running = true, .canOpen = true, .hasClients = false, .now = kSecond};
}

// Ticks every 500 ms for `duration`, applying what the policy asks for. Returns how many times the portal changed.
static int Run(PortalPolicy& policy, PortalPolicy::Inputs& in, int64_t duration)
{
  int changes = 0;
  for (int64_t end = in.now + duration; in.now < end; in.now += kSecond / 2) {
    Action action = policy.tick(in);
    if (action == Action::None) continue;
    ++changes;
    in.running = action == Action::Open;
  }
  return changes;
}

TEST_CASE("Finishing setup closes the portal once online", "[captive_portal][policy]")
{
  PortalPolicy policy(kAutoClose);
  auto in       = Online();
  in.connected  = false;
  in.hasClients = true;
  policy.closeWhenOnline(true);
  TEST_ASSERT_TRUE(policy.tick(in) == Action::None);
  in.connected = true;
  TEST_ASSERT_TRUE(policy.tick(in) == Action::CloseDone);
  in.running = false;
  TEST_ASSERT_EQUAL(0, Run(policy, in, 600 * kSecond));
}

TEST_CASE("An idle portal closes after the delay, a used one does not", "[captive_portal][policy]")
{
  PortalPolicy policy(kAutoClose);
  auto in       = Online();
  in.hasClients = true;
  TEST_ASSERT_EQUAL(0, Run(policy, in, 2 * kAutoClose));
  in.hasClients = false;
  TEST_ASSERT_EQUAL(0, Run(policy, in, kAutoClose - kSecond));
  TEST_ASSERT_EQUAL(1, Run(policy, in, 2 * kSecond));
  TEST_ASSERT_FALSE(in.running);
}

TEST_CASE("Without a working RF pin the portal stays open instead of flapping", "[captive_portal][policy]")
{
  PortalPolicy policy(kAutoClose);
  auto in = Online();
  in.rfOk = false;
  policy.closeWhenOnline(true);
  TEST_ASSERT_EQUAL(0, Run(policy, in, 600 * kSecond));
  TEST_ASSERT_TRUE(in.running);

  // The wish to close was kept
  in.rfOk = true;
  TEST_ASSERT_TRUE(policy.tick(in) == Action::CloseDone);
}

TEST_CASE("Always enabled wins over both closes", "[captive_portal][policy]")
{
  PortalPolicy policy(kAutoClose);
  auto in          = Online();
  in.alwaysEnabled = true;
  policy.closeWhenOnline(true);
  TEST_ASSERT_EQUAL(0, Run(policy, in, 600 * kSecond));
}

TEST_CASE("The startup grace period holds back a configured hub's portal", "[captive_portal][policy]")
{
  auto offline      = Online();
  offline.running   = false;
  offline.connected = false;
  // Lost its account while booting: only then would the portal be needed at all
  offline.configured = false;

  PortalPolicy policy(kAutoClose);
  policy.startGrace(30 * kSecond);
  TEST_ASSERT_TRUE(policy.tick(offline) == Action::None);
  offline.now = 30 * kSecond;
  TEST_ASSERT_TRUE(policy.tick(offline) == Action::Open);
}

TEST_CASE("The grace period does not delay a portal that is needed anyway", "[captive_portal][policy]")
{
  auto offline      = Online();
  offline.running   = false;
  offline.connected = false;

  auto alwaysEnabled          = offline;
  alwaysEnabled.alwaysEnabled = true;
  PortalPolicy a(kAutoClose);
  a.startGrace(30 * kSecond);
  TEST_ASSERT_TRUE(a.tick(alwaysEnabled) == Action::Open);

  auto noRf = offline;
  noRf.rfOk = false;
  PortalPolicy b(kAutoClose);
  b.startGrace(30 * kSecond);
  TEST_ASSERT_TRUE(b.tick(noRf) == Action::Open);
}

TEST_CASE("The portal does not open while an old one is still being torn down", "[captive_portal][policy]")
{
  PortalPolicy policy(kAutoClose);
  auto in       = Online();
  in.configured = false;
  in.running    = false;
  in.canOpen    = false;
  TEST_ASSERT_TRUE(policy.tick(in) == Action::None);
  in.canOpen = true;
  TEST_ASSERT_TRUE(policy.tick(in) == Action::Open);
}

TEST_CASE("A release followed by a new force-close keeps the portal closed", "[captive_portal][forceclose]")
{
  ForceCloseState state;
  state.acknowledge(state.request());

  // Both before the manager runs again
  state.release();
  const uint32_t second = state.request();
  TEST_ASSERT_TRUE(state.get().active);
  TEST_ASSERT_FALSE(state.isAcknowledged(second));

  state.acknowledge(state.get().request);
  TEST_ASSERT_TRUE(state.isAcknowledged(second));
}

TEST_CASE("An answer to a timed-out force-close does not count for the next", "[captive_portal][forceclose]")
{
  ForceCloseState state;
  const uint32_t first = state.request();
  const auto seen      = state.get();  // The manager starts closing for it
  state.release();                     // Timed out
  const uint32_t second = state.request();

  state.acknowledge(seen.request);
  TEST_ASSERT_TRUE(state.isAcknowledged(first));
  TEST_ASSERT_FALSE(state.isAcknowledged(second));
}
