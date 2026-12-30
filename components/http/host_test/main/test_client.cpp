#include "unity.h"

#include "fake_http_client.h"
#include "http/HTTPRequestManager.h"

#include <array>

using namespace OpenShock;
using Fake::Exchange;
using Fake::http;
using HTTP::RequestResult;

namespace {
  constexpr std::array<uint16_t, 1> kOk = {200};

  struct Outcome {
    RequestResult result;
    std::size_t received;
    int64_t took;
  };

  Outcome Get(HTTP::Client& client, const char* url, uint32_t timeoutMs = 10'000, uint32_t stallMs = 0)
  {
    const int64_t begin = http.now;
    auto response       = client.Download(url, {}, [](int) { return true; }, [](std::size_t, const uint8_t*, std::size_t) { return true; }, kOk, timeoutMs, stallMs);
    return {response.result, response.data, http.now - begin};
  }

  void ExpectResult(RequestResult expected, const Outcome& outcome)
  {
    TEST_ASSERT_EQUAL(static_cast<int>(expected), static_cast<int>(outcome.result));
  }
}  // namespace

TEST_CASE("A server that doesn't answer times out", "[http]")
{
  Fake::Reset({{.headerDelayMs = Exchange::kNever}});
  HTTP::Client client;
  const Outcome outcome = Get(client, "https://a.test/x");
  ExpectResult(RequestResult::TimedOut, outcome);
  TEST_ASSERT_EQUAL_INT64(10'000, outcome.took);
}

TEST_CASE("A connection the server closes on a new socket fails without a retry", "[http]")
{
  Fake::Reset({{.closed = true}});
  HTTP::Client client;
  ExpectResult(RequestResult::RequestFailed, Get(client, "https://a.test/x"));
}

TEST_CASE("A dead kept-alive socket leaves time to ask again on a new one", "[http]")
{
  for (Exchange dead : {Exchange {.headerDelayMs = Exchange::kNever}, Exchange {.closed = true}}) {
    Fake::Reset({
      {.length = 10},
      dead, {.headerDelayMs = 3000, .length = 20}
    });
    HTTP::Client client;
    ExpectResult(RequestResult::Success, Get(client, "https://a.test/1"));
    const Outcome outcome = Get(client, "https://a.test/2");
    ExpectResult(RequestResult::Success, outcome);
    TEST_ASSERT_EQUAL(20, outcome.received);
    TEST_ASSERT_LESS_THAN(10'000, outcome.took);
    TEST_ASSERT_EQUAL(1, http.handles);  // reconnected on the handle that holds the TLS session
  }

  // Not alive on the new socket either
  Fake::Reset({{.length = 10}, {.headerDelayMs = Exchange::kNever}, {.headerDelayMs = Exchange::kNever}});
  HTTP::Client client;
  ExpectResult(RequestResult::Success, Get(client, "https://a.test/1"));
  const Outcome outcome = Get(client, "https://a.test/2");
  ExpectResult(RequestResult::TimedOut, outcome);
  TEST_ASSERT_EQUAL_INT64(10'000, outcome.took);
}

TEST_CASE("A URL the client can't take never sends the previous one again", "[http]")
{
  Fake::Reset({{.length = 10}, {.length = 10}});
  HTTP::Client client;
  ExpectResult(RequestResult::Success, Get(client, "https://a.test/1"));
  http.rejectUrl = true;
  ExpectResult(RequestResult::InvalidURL, Get(client, "https://a.test/ bad"));
  TEST_ASSERT_EQUAL(1, http.requested.size());
  TEST_ASSERT_EQUAL(0, http.openHandles);

  http.rejectUrl = false;
  ExpectResult(RequestResult::Success, Get(client, "https://a.test/2"));
  TEST_ASSERT_EQUAL_STRING("https://a.test/2", http.requested.back().c_str());
}

TEST_CASE("A handle is only reused for the same scheme, host and port", "[http]")
{
  Fake::Reset({{.length = 1}, {.length = 1}, {.length = 1}, {.length = 1}, {.length = 1}});
  HTTP::Client client;
  ExpectResult(RequestResult::Success, Get(client, "https://a.test/1"));
  ExpectResult(RequestResult::Success, Get(client, "https://A.test?q=http://b.test/"));
  TEST_ASSERT_EQUAL(1, http.handles);
  ExpectResult(RequestResult::Success, Get(client, "http://a.test/1"));
  TEST_ASSERT_EQUAL(2, http.handles);
  ExpectResult(RequestResult::Success, Get(client, "http://a.test:8080/1"));
  TEST_ASSERT_EQUAL(3, http.handles);
  http.now += 10'000;
  ExpectResult(RequestResult::Success, Get(client, "http://[::1]:8080/1"));
  TEST_ASSERT_EQUAL(4, http.handles);
}

TEST_CASE("A slow but steady download outlives the request timeout when asked to", "[http]")
{
  const Exchange slow = {.length = 1'600'000, .bytesPerMs = 4};  // 400 s
  Fake::Reset({slow});
  {
    HTTP::Client client;
    ExpectResult(RequestResult::TimedOut, Get(client, "https://a.test/x", 180'000));
  }
  Fake::Reset({slow});
  HTTP::Client client;
  const Outcome outcome = Get(client, "https://a.test/x", 30'000, 30'000);
  ExpectResult(RequestResult::Success, outcome);
  TEST_ASSERT_EQUAL(1'600'000, outcome.received);
}

TEST_CASE("A download that stalls or crawls is given up on", "[http]")
{
  Fake::Reset({
    {.length = 1'600'000, .stallAt = 500'000}
  });
  {
    HTTP::Client client;
    const Outcome outcome = Get(client, "https://a.test/x", 30'000, 30'000);
    ExpectResult(RequestResult::TimedOut, outcome);
    TEST_ASSERT_LESS_THAN(31'000, outcome.took);
  }
  for (bool chunked : {false, true}) {
    Fake::Reset({
      {.length = 1'600'000, .chunked = chunked, .bytesPerMs = 1}
    });  // 1600 s
    HTTP::Client client;
    const Outcome outcome = Get(client, "https://a.test/x", 30'000, 30'000);
    ExpectResult(RequestResult::TimedOut, outcome);
    TEST_ASSERT_LESS_THAN(1'000'000, outcome.took);
  }
}
