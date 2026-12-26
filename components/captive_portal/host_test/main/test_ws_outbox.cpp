// The websocket client table and send queue, with the drain loop WebSocketEndpoint runs on the httpd task.
#include "unity.h"

#include "captiveportal/WsOutbox.h"

#include <map>
#include <set>

using OpenShock::CaptivePortal::WsOutbox;

static constexpr uint8_t kData[] = {1, 2, 3};

namespace {
  // What httpd sees: sends per fd, some of which always time out
  struct FakeHttpd {
    std::set<int> stalled;
    std::map<int, int> sends;

    // One work item, as WebSocketEndpoint::drainSends: ends early on a stall. Returns how many sends stalled.
    int drain(WsOutbox& outbox, int maxSends = 8)
    {
      for (int i = 0; i < maxSends; ++i) {
        auto send = outbox.next();
        if (!send) return 0;
        ++sends[send->fd];
        if (stalled.contains(send->fd)) {
          outbox.fail(send->id);
          return 1;
        }
      }
      return 0;
    }
  };
}  // namespace

TEST_CASE("A stalled client gets one send, a healthy one gets everything", "[captive_portal][ws]")
{
  WsOutbox outbox(4, 32);
  FakeHttpd httpd;
  httpd.stalled = {50};
  TEST_ASSERT_EQUAL(0, outbox.open(50));
  TEST_ASSERT_EQUAL(1, outbox.open(51));

  for (int i = 0; i < 32; ++i) {
    TEST_ASSERT_TRUE(outbox.broadcast(true, kData));
  }
  TEST_ASSERT_FALSE(outbox.broadcast(true, kData));  // Full

  int stalls = 0;
  while (outbox.hasPending()) {
    const int stalledNow = httpd.drain(outbox);
    TEST_ASSERT_LESS_OR_EQUAL(1, stalledNow);  // httpd gets a turn after every stall
    stalls += stalledNow;
  }
  TEST_ASSERT_EQUAL(1, stalls);
  TEST_ASSERT_EQUAL(1, httpd.sends[50]);
  TEST_ASSERT_EQUAL(32, httpd.sends[51]);

  // Its close is asked for once
  TEST_ASSERT_EQUAL(50, outbox.takeCloseRequest());
  TEST_ASSERT_EQUAL(-1, outbox.takeCloseRequest());
}

TEST_CASE("A failed client no longer counts and its frames are not accepted", "[captive_portal][ws]")
{
  WsOutbox outbox(1, 4);
  const uint8_t id = outbox.open(50);
  outbox.fail(id);
  TEST_ASSERT_FALSE(outbox.hasClients());
  TEST_ASSERT_EQUAL(WsOutbox::kNoClient, outbox.idForFd(50));
  TEST_ASSERT_FALSE(outbox.queue(id, true, kData));
  TEST_ASSERT_TRUE(outbox.isFull());  // The slot is only free once the socket is closed
  TEST_ASSERT_EQUAL(id, outbox.close(50));
  TEST_ASSERT_FALSE(outbox.isFull());
}

TEST_CASE("A close request that could not be queued is made again", "[captive_portal][ws]")
{
  WsOutbox outbox(2, 4);
  outbox.fail(outbox.open(50));
  TEST_ASSERT_EQUAL(50, outbox.takeCloseRequest());
  outbox.closeRequestFailed(50);
  TEST_ASSERT_TRUE(outbox.hasCloseRequests());
  TEST_ASSERT_EQUAL(50, outbox.takeCloseRequest());
  TEST_ASSERT_FALSE(outbox.hasCloseRequests());
}

TEST_CASE("Queued messages never reach a new client on a reused fd", "[captive_portal][ws]")
{
  WsOutbox outbox(2, 8);
  const uint8_t id = outbox.open(50);
  TEST_ASSERT_TRUE(outbox.queue(id, true, kData));
  TEST_ASSERT_TRUE(outbox.broadcast(true, kData));
  outbox.close(50);
  TEST_ASSERT_FALSE(outbox.hasPending());

  TEST_ASSERT_EQUAL(id, outbox.open(50));
  TEST_ASSERT_FALSE(outbox.next().has_value());
}

TEST_CASE("A client rejected by a full table is never registered by its frames", "[captive_portal][ws]")
{
  WsOutbox outbox(2, 4);
  outbox.open(50);
  outbox.open(51);
  TEST_ASSERT_TRUE(outbox.isFull());
  TEST_ASSERT_EQUAL(WsOutbox::kNoClient, outbox.open(52));

  outbox.close(50);
  TEST_ASSERT_EQUAL(WsOutbox::kNoClient, outbox.idForFd(52));
  outbox.close(52);
  outbox.close(51);
  TEST_ASSERT_FALSE(outbox.hasClients());
}

TEST_CASE("Messages go out in order, and to the client they are for", "[captive_portal][ws]")
{
  WsOutbox outbox(2, 8);
  const uint8_t a      = outbox.open(50);
  const uint8_t b      = outbox.open(51);
  const uint8_t text[] = {'t'};
  TEST_ASSERT_TRUE(outbox.queue(b, false, text));
  TEST_ASSERT_TRUE(outbox.broadcast(true, kData));

  auto first = outbox.next();
  TEST_ASSERT_TRUE(first.has_value());
  TEST_ASSERT_EQUAL(51, first->fd);
  TEST_ASSERT_FALSE(first->binary);
  TEST_ASSERT_EQUAL('t', first->data->at(0));
  TEST_ASSERT_EQUAL(a, outbox.next()->id);
  TEST_ASSERT_EQUAL(b, outbox.next()->id);
  TEST_ASSERT_FALSE(outbox.next().has_value());
}

TEST_CASE("A broadcast with nobody connected is not kept", "[captive_portal][ws]")
{
  WsOutbox outbox(2, 1);
  TEST_ASSERT_TRUE(outbox.broadcast(true, kData));
  TEST_ASSERT_FALSE(outbox.hasPending());
}
