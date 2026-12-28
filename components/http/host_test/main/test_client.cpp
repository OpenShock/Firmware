#include "unity.h"

#include "fake_http_client.h"
#include "http/HTTPRequestManager.h"

#include <algorithm>
#include <array>
#include <string>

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

  struct PostOutcome : Outcome {
    int code;
  };

  std::string Body(std::size_t length)
  {
    std::string body(length, '\0');
    for (std::size_t i = 0; i < length; ++i) {
      body[i] = static_cast<char>('a' + i % 23);
    }
    return body;
  }

  // Cancels when it is asked for the byte at `cancelAt`
  PostOutcome Post(HTTP::Client& client, const char* url, std::size_t length = 10'000, std::size_t cancelAt = SIZE_MAX, uint32_t timeoutMs = 10'000)
  {
    const int64_t begin    = http.now;
    const std::string body = Body(length);
    std::size_t next       = 0;
    auto produce           = [&](std::size_t offset, uint8_t* buffer, std::size_t capacity) -> int {
      TEST_ASSERT_EQUAL(next, offset);  // never back to the start
      if (offset >= cancelAt) {
        return -1;
      }
      const std::size_t n = std::min(capacity, length - offset);
      std::copy_n(body.data() + offset, n, buffer);
      next += n;
      return static_cast<int>(n);
    };
    auto response = client.Upload(url, {}, length, produce, kOk, timeoutMs);
    return {
      {response.result, response.data, http.now - begin},
      response.code
    };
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

TEST_CASE("An upload is sent whole, once", "[http][upload]")
{
  Fake::Reset({{.length = 5}});
  HTTP::Client client;
  const PostOutcome outcome = Post(client, "https://a.test/up");
  ExpectResult(RequestResult::Success, outcome);
  TEST_ASSERT_EQUAL(200, outcome.code);
  TEST_ASSERT_EQUAL(5, outcome.received);
  TEST_ASSERT_TRUE(http.uploaded == Body(10'000));
  TEST_ASSERT_EQUAL(1, http.requested.size());
  TEST_ASSERT_TRUE(http.posted[0]);
}

TEST_CASE("An upload callback cannot send more than the supplied buffer", "[http][upload]")
{
  Fake::Reset({{.length = 0}});
  HTTP::Client client;
  auto overreport = [](std::size_t, uint8_t*, std::size_t capacity) {
    return static_cast<int>(capacity + 1);
  };
  auto response = client.Upload("https://a.test/up", {}, 10'000, overreport, kOk);
  TEST_ASSERT_EQUAL(static_cast<int>(RequestResult::Cancelled), static_cast<int>(response.result));
  TEST_ASSERT_TRUE(http.uploaded.empty());
  TEST_ASSERT_EQUAL(1, http.requested.size());
}

TEST_CASE("A 413 sent before the whole upload was read is reported", "[http][upload]")
{
  for (bool stalls : {false, true}) {
    Fake::Reset({
      {.status = 413, .length = 20, .uploadLimit = 3000, .uploadStalls = stalls}
    });
    HTTP::Client client;
    const PostOutcome outcome = Post(client, "https://a.test/up");
    ExpectResult(RequestResult::CodeRejected, outcome);
    TEST_ASSERT_EQUAL(413, outcome.code);
    TEST_ASSERT_LESS_THAN(10'000, outcome.took);
    TEST_ASSERT_EQUAL(3000, http.uploaded.size());
    TEST_ASSERT_EQUAL(1, http.requested.size());
    TEST_ASSERT_EQUAL(0, http.openHandles);  // the rest of the body is still owed on that connection
  }
}

TEST_CASE("A 429 sent before the whole upload was read holds requests back for its Retry-After", "[http][upload]")
{
  Fake::Reset({
    {.status = 429, .uploadLimit = 3000, .retryAfter = "30"},
    {.length = 10}
  });
  HTTP::Client client;
  PostOutcome outcome = Post(client, "https://a.test/up");
  ExpectResult(RequestResult::RateLimited, outcome);
  TEST_ASSERT_EQUAL(429, outcome.code);

  http.now += 29'000;
  outcome = Post(client, "https://a.test/up");
  ExpectResult(RequestResult::RateLimited, outcome);
  TEST_ASSERT_EQUAL(0, outcome.code);
  TEST_ASSERT_EQUAL(1, http.requested.size());

  http.now += 2'000;
  ExpectResult(RequestResult::Success, Get(client, "https://a.test/x"));
  TEST_ASSERT_EQUAL(2, http.requested.size());
}

TEST_CASE("An upload that was cut short is no success, whatever the server says", "[http][upload]")
{
  Fake::Reset({{.uploadLimit = 3000}});
  HTTP::Client client;
  const PostOutcome outcome = Post(client, "https://a.test/up");
  ExpectResult(RequestResult::RequestFailed, outcome);
  TEST_ASSERT_EQUAL(200, outcome.code);
  TEST_ASSERT_EQUAL(0, http.openHandles);
}

TEST_CASE("An upload that breaks off without an answer fails in time", "[http][upload]")
{
  struct {
    Exchange exchange;
    RequestResult expected;
    int64_t atMost;
  } const cases[] = {
    {                                         {.closed = true, .uploadLimit = 3000}, RequestResult::RequestFailed,      0},
    {                      {.headerDelayMs = Exchange::kNever, .uploadLimit = 3000}, RequestResult::RequestFailed,  2'000},
    {{.headerDelayMs = Exchange::kNever, .uploadLimit = 3000, .uploadStalls = true},      RequestResult::TimedOut, 10'000},
  };
  for (const auto& c : cases) {
    Fake::Reset({c.exchange});
    HTTP::Client client;
    const PostOutcome outcome = Post(client, "https://a.test/up");
    ExpectResult(c.expected, outcome);
    TEST_ASSERT_EQUAL(0, outcome.code);
    TEST_ASSERT_LESS_OR_EQUAL_INT64(c.atMost, outcome.took);
    TEST_ASSERT_EQUAL(1, http.requested.size());
    TEST_ASSERT_EQUAL(0, http.openHandles);
  }
}

TEST_CASE("Cancelling an upload doesn't wait for an answer", "[http][upload]")
{
  Fake::Reset({{.status = 413}});
  HTTP::Client client;
  const PostOutcome outcome = Post(client, "https://a.test/up", 10'000, 2048);
  ExpectResult(RequestResult::Cancelled, outcome);
  TEST_ASSERT_EQUAL(0, outcome.code);
  TEST_ASSERT_EQUAL(2048, http.uploaded.size());
  TEST_ASSERT_EQUAL(0, http.headerFetches);
  TEST_ASSERT_EQUAL(1, http.requested.size());
  TEST_ASSERT_EQUAL(0, http.openHandles);
}

TEST_CASE("A POST is not replayed on a dead kept-alive socket, a GET is", "[http][upload]")
{
  // Dies while the body is sent, or only after all of it went out
  for (std::size_t limit : {std::size_t {0}, SIZE_MAX}) {
    const Exchange dead = {.closed = true, .uploadLimit = limit};
    Fake::Reset({{.length = 10}, dead, {.length = 10}, dead, {.length = 20}});
    HTTP::Client client;
    ExpectResult(RequestResult::Success, Get(client, "https://a.test/1"));
    ExpectResult(RequestResult::RequestFailed, Post(client, "https://a.test/up"));
    TEST_ASSERT_EQUAL(2, http.requested.size());

    ExpectResult(RequestResult::Success, Get(client, "https://a.test/2"));
    http.now += 1'000;
    const Outcome retried = Get(client, "https://a.test/3");
    ExpectResult(RequestResult::Success, retried);
    TEST_ASSERT_EQUAL(20, retried.received);
    TEST_ASSERT_EQUAL(5, http.requested.size());
    TEST_ASSERT_EQUAL(1, std::ranges::count(http.posted, true));
  }
}
