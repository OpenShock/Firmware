#include "unity.h"

#include "captiveportal/WebSocketEndpoint.h"
#include "fake_httpd.h"
#include "visual/VisualStateManager.h"

#include <freertos/task.h>
#include <sys/socket.h>
#include <unistd.h>

#include <memory>
#include <string>

using namespace OpenShock;
using CaptivePortal::WebSocketEndpoint;

static std::unique_ptr<WebSocketEndpoint> makeEndpoint()
{
  FakeHttpd::Reset();
  auto endpoint = std::make_unique<WebSocketEndpoint>();
  endpoint->registerHandler(FakeHttpd::Handle());
  return endpoint;
}

static bool broadcast(WebSocketEndpoint& endpoint, char c)
{
  const uint8_t data[] = {static_cast<uint8_t>(c)};
  return endpoint.broadcastMessageBIN(data);
}

TEST_CASE("Only the current subprotocol is accepted", "[portal][ws]")
{
  auto endpoint               = makeEndpoint();
  const char* const refused[] = {
    "flatbuffers",
    "flatbuffers.v1",
    "flatbuffers.v22",
    "FLATBUFFERS.V2",
    "",
    "flatbuffers.v2, and-more-than-httpd-reads-of-this-header",
  };
  for (const char* offered : refused) {
    FakeHttpd::Headers["Sec-WebSocket-Protocol"] = offered;
    TEST_ASSERT_FALSE_MESSAGE(FakeHttpd::Connect(10), offered);
    TEST_ASSERT_EQUAL_STRING("400", FakeHttpd::Status.c_str());
  }
  FakeHttpd::Headers.erase("Sec-WebSocket-Protocol");
  TEST_ASSERT_FALSE(FakeHttpd::Connect(10));
  TEST_ASSERT_FALSE(endpoint->hasClients());

  FakeHttpd::Headers["Sec-WebSocket-Protocol"] = "flatbuffers.v3, flatbuffers.v2";
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  TEST_ASSERT_EQUAL_STRING("RN", FakeHttpd::Sessions[10].sent.c_str());
  TEST_ASSERT_EQUAL_STRING("flatbuffers.v2", FakeHttpd::Routes.front().supported_subprotocol);
}

TEST_CASE("A handshake from another origin or for another host is refused", "[portal][ws]")
{
  auto endpoint                = makeEndpoint();
  FakeHttpd::Headers["Origin"] = "http://evil.example";
  TEST_ASSERT_FALSE(FakeHttpd::Connect(10));
  TEST_ASSERT_EQUAL_STRING("403", FakeHttpd::Status.c_str());

  FakeHttpd::Headers["Origin"] = "http://4.3.2.1";
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  FakeHttpd::ForeignHost = true;
  TEST_ASSERT_FALSE(FakeHttpd::Connect(11));
}

TEST_CASE("A stalled client costs one send and no healthy client misses a message", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  TEST_ASSERT_TRUE(FakeHttpd::Connect(9));
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  TEST_ASSERT_TRUE(FakeHttpd::Connect(11));
  FakeHttpd::Sessions[9].sent.clear();
  FakeHttpd::Sessions[10].stalled      = true;
  FakeHttpd::Sessions[10].sendAttempts = 0;
  FakeHttpd::Sessions[11].sent.clear();

  std::string expected;
  for (int i = 0; i < CONFIG_OPENSHOCK_PORTAL_WS_MAX_QUEUED_SENDS; ++i) {
    char c = static_cast<char>('A' + i);
    TEST_ASSERT_TRUE(broadcast(*endpoint, c));
    expected += c;
  }
  TEST_ASSERT_FALSE(broadcast(*endpoint, '!'));  // Bounded

  // The first drain ends at the failed send, behind the close it queued: httpd gets its turn
  TEST_ASSERT_TRUE(FakeHttpd::RunWork());
  TEST_ASSERT_EQUAL(1, FakeHttpd::Sessions[10].sendAttempts);
  TEST_ASSERT_EQUAL_STRING("A", FakeHttpd::Sessions[9].sent.c_str());
  TEST_ASSERT_EQUAL_STRING("", FakeHttpd::Sessions[11].sent.c_str());
  TEST_ASSERT_TRUE(FakeHttpd::RunWork());
  TEST_ASSERT_EQUAL(0, FakeHttpd::Sessions.count(10));

  // Nobody gets the interrupted message twice
  FakeHttpd::RunAllWork();
  TEST_ASSERT_EQUAL_STRING(expected.c_str(), FakeHttpd::Sessions[9].sent.c_str());
  TEST_ASSERT_EQUAL_STRING(expected.c_str(), FakeHttpd::Sessions[11].sent.c_str());
}

TEST_CASE("A broadcast stops between recipients when shutdown starts", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  TEST_ASSERT_TRUE(FakeHttpd::Connect(9));
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  FakeHttpd::Sessions[9].afterSend = [&endpoint] {
    endpoint->beginStop();
  };
  TEST_ASSERT_TRUE(broadcast(*endpoint, 'A'));
  FakeHttpd::RunAllWork();
  TEST_ASSERT_EQUAL_STRING("RNA", FakeHttpd::Sessions[9].sent.c_str());
  TEST_ASSERT_EQUAL_STRING("RN", FakeHttpd::Sessions[10].sent.c_str());
}

TEST_CASE("A slow successful send yields and resumes before the next message", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  TEST_ASSERT_TRUE(FakeHttpd::Connect(9));
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  FakeHttpd::Sessions[9].afterSend = [] {
    vTaskDelay(pdMS_TO_TICKS(300));
  };
  TEST_ASSERT_TRUE(broadcast(*endpoint, 'A'));
  TEST_ASSERT_TRUE(broadcast(*endpoint, 'B'));
  TEST_ASSERT_TRUE(FakeHttpd::RunWork());
  FakeHttpd::Sessions[9].afterSend = nullptr;
  TEST_ASSERT_EQUAL_STRING("RNA", FakeHttpd::Sessions[9].sent.c_str());
  TEST_ASSERT_EQUAL_STRING("RN", FakeHttpd::Sessions[10].sent.c_str());
  FakeHttpd::RunAllWork();
  TEST_ASSERT_EQUAL_STRING("RNAB", FakeHttpd::Sessions[9].sent.c_str());
  TEST_ASSERT_EQUAL_STRING("RNAB", FakeHttpd::Sessions[10].sent.c_str());
}

TEST_CASE("A replacement session in a previously served slot receives a resumed broadcast", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  TEST_ASSERT_TRUE(FakeHttpd::Connect(9));
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  TEST_ASSERT_TRUE(FakeHttpd::Connect(11));
  FakeHttpd::Sessions[10].stalled = true;
  TEST_ASSERT_TRUE(broadcast(*endpoint, 'A'));
  TEST_ASSERT_TRUE(FakeHttpd::RunWork());
  TEST_ASSERT_EQUAL_STRING("RNA", FakeHttpd::Sessions[9].sent.c_str());
  FakeHttpd::Close(9);
  TEST_ASSERT_TRUE(FakeHttpd::Connect(9));
  FakeHttpd::RunAllWork();
  TEST_ASSERT_EQUAL_STRING("RNA", FakeHttpd::Sessions[9].sent.c_str());
  TEST_ASSERT_EQUAL_STRING("RNA", FakeHttpd::Sessions[11].sent.c_str());
}

TEST_CASE("A close httpd had no room for is retried, and the client is not sent to meanwhile", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  FakeHttpd::Sessions[10].stalled = true;
  TEST_ASSERT_TRUE(broadcast(*endpoint, 'A'));
  FakeHttpd::WorkCapacity = 0;
  TEST_ASSERT_TRUE(FakeHttpd::RunWork());
  TEST_ASSERT_EQUAL(0, FakeHttpd::PendingWork());
  TEST_ASSERT_FALSE(endpoint->hasClients());  // Doesn't hold the portal open
  const uint8_t data[] = {'x'};
  TEST_ASSERT_FALSE(endpoint->sendMessageBIN(0, data));

  FakeHttpd::WorkCapacity = 8;
  endpoint->retryDrain();
  FakeHttpd::RunAllWork();
  TEST_ASSERT_EQUAL(1, FakeHttpd::Released.size());
  TEST_ASSERT_EQUAL(0, FakeHttpd::Sessions.size());
  endpoint->retryDrain();
  TEST_ASSERT_EQUAL(0, FakeHttpd::PendingWork());
}

TEST_CASE("Stopping drops the queue instead of sending it", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  FakeHttpd::Sessions[10].sent.clear();
  TEST_ASSERT_TRUE(broadcast(*endpoint, 'A'));
  endpoint->beginStop();
  FakeHttpd::RunAllWork();
  TEST_ASSERT_EQUAL_STRING("", FakeHttpd::Sessions[10].sent.c_str());
  TEST_ASSERT_FALSE(broadcast(*endpoint, 'B'));
}

TEST_CASE("A client over the limit never takes a slot", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  for (int i = 0; i < CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS; ++i) {
    TEST_ASSERT_TRUE(FakeHttpd::Connect(10 + i));
  }
  TEST_ASSERT_FALSE(FakeHttpd::Connect(50));
  TEST_ASSERT_EQUAL_STRING("503 Service Unavailable", FakeHttpd::Status.c_str());

  // A frame from a session the endpoint doesn't know closes it, even with a slot free
  FakeHttpd::Close(10);
  FakeHttpd::Sessions[50].webSocket = true;
  TEST_ASSERT_FALSE(FakeHttpd::Frame(50));
  TEST_ASSERT_EQUAL(0, FakeHttpd::Received.size());

  for (int i = 1; i < CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS; ++i) {
    TEST_ASSERT_TRUE(FakeHttpd::Frame(10 + i));
    FakeHttpd::Close(10 + i);
  }
  TEST_ASSERT_FALSE(endpoint->hasClients());
  TEST_ASSERT_TRUE(FakeHttpd::Connect(60));
}

TEST_CASE("A client that can't be greeted is closed and gives its slot back", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  TEST_ASSERT_FALSE(FakeHttpd::Connect(10, true));
  TEST_ASSERT_FALSE(endpoint->hasClients());
  TEST_ASSERT_EQUAL(1, FakeHttpd::Released.size());
}

TEST_CASE("LED notices from before Ready skip a reused slot but reach existing observers", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  TEST_ASSERT_TRUE(FakeHttpd::Connect(11));
  const uint8_t failed[]  = {'F'};
  const uint8_t ended[]   = {'E'};
  const uint8_t current[] = {'C'};

  // One notice has reached the send queue. Another is still waiting on the event loop.
  TEST_ASSERT_TRUE(endpoint->broadcastLedStatus(++VisualStateManager::lastNoticeId, failed));
  const auto delayed = ++VisualStateManager::lastNoticeId;
  FakeHttpd::Close(10);
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  TEST_ASSERT_TRUE(endpoint->broadcastLedStatus(delayed, ended));
  TEST_ASSERT_TRUE(endpoint->broadcastLedStatus(++VisualStateManager::lastNoticeId, current));
  FakeHttpd::RunAllWork();

  TEST_ASSERT_EQUAL_STRING("RNC", FakeHttpd::Sessions[10].sent.c_str());
  TEST_ASSERT_EQUAL_STRING("RNFEC", FakeHttpd::Sessions[11].sent.c_str());
}

TEST_CASE("Resuming a stalled LED broadcast skips clients that joined during the retry", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  TEST_ASSERT_TRUE(FakeHttpd::Connect(9));
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  TEST_ASSERT_TRUE(FakeHttpd::Connect(11));
  FakeHttpd::Sessions[9].stalled = true;
  const uint8_t ended[]          = {'E'};
  TEST_ASSERT_TRUE(endpoint->broadcastLedStatus(++VisualStateManager::lastNoticeId, ended));
  TEST_ASSERT_TRUE(FakeHttpd::RunWork());
  FakeHttpd::Close(10);
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  FakeHttpd::RunAllWork();
  TEST_ASSERT_EQUAL_STRING("RN", FakeHttpd::Sessions[10].sent.c_str());
  TEST_ASSERT_EQUAL_STRING("RNE", FakeHttpd::Sessions[11].sent.c_str());
}

TEST_CASE("A queued reply does not reach the next client on the same fd and slot", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  const uint8_t data[] = {'x'};
  TEST_ASSERT_TRUE(endpoint->sendMessageBIN(0, data));
  FakeHttpd::Close(10);
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  FakeHttpd::RunAllWork();
  TEST_ASSERT_EQUAL_STRING("RN", FakeHttpd::Sessions[10].sent.c_str());
}

TEST_CASE("A write cut short by a timeout is a failure", "[portal][ws]")
{
  auto endpoint = makeEndpoint();
  TEST_ASSERT_TRUE(FakeHttpd::Connect(10));
  httpd_send_func_t sendFn = FakeHttpd::Sessions[10].sendFn;
  TEST_ASSERT_TRUE(sendFn != nullptr);

  int fds[2];
  TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, fds));
  TEST_ASSERT_EQUAL(4, sendFn(FakeHttpd::Handle(), fds[0], "abcd", 4, 0));

  // More than the socket buffer holds: without a reader, the write stops part way
  const std::string big(8 * 1024 * 1024, 'x');
  TEST_ASSERT_EQUAL(HTTPD_SOCK_ERR_TIMEOUT, sendFn(FakeHttpd::Handle(), fds[0], big.data(), big.size(), MSG_DONTWAIT));
  TEST_ASSERT_EQUAL(HTTPD_SOCK_ERR_TIMEOUT, sendFn(FakeHttpd::Handle(), fds[0], big.data(), big.size(), MSG_DONTWAIT));
  close(fds[1]);
  TEST_ASSERT_EQUAL(HTTPD_SOCK_ERR_FAIL, sendFn(FakeHttpd::Handle(), fds[0], "abcd", 4, MSG_NOSIGNAL));
  close(fds[0]);
}
