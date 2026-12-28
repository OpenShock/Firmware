#include "unity.h"

#include "captiveportal/HttpUtils.h"
#include "fake_httpd.h"

using namespace OpenShock;

static int s_handled = 0;

static esp_err_t countingHandler(httpd_req_t*)
{
  ++s_handled;
  return ESP_OK;
}

// Whether a request with this method and Origin (null: none) reaches its handler
static bool reaches(int method, const char* origin)
{
  if (origin != nullptr) {
    FakeHttpd::Headers["Origin"] = origin;
  } else {
    FakeHttpd::Headers.erase("Origin");
  }
  FakeHttpd::Status.clear();
  FakeHttpd::Routes.clear();
  CaptivePortal::registerHandler<countingHandler>(FakeHttpd::Handle(), "/api/test", method, nullptr);

  httpd_req_t req;
  req.method = method;
  int before = s_handled;
  TEST_ASSERT_EQUAL(ESP_OK, FakeHttpd::Routes.front().handler(&req));
  return s_handled != before;
}

TEST_CASE("Another website can't reach a state-changing route", "[portal][origin]")
{
  FakeHttpd::Reset();
  const char* const origins[] = {
    "http://evil.example",
    "null",
    "",
    "https://4.3.2.1",
    "http://4.3.2.1:8080",
    "http://4.3.2.10",
    "http://localhost.evil.example",
    "http://a-very-long-name-that-does-not-fit.example",
  };
  for (int method : {HTTP_POST, HTTP_PUT, HTTP_DELETE}) {
    for (const char* origin : origins) {
      TEST_ASSERT_FALSE_MESSAGE(reaches(method, origin), origin);
      TEST_ASSERT_EQUAL_STRING("403 Forbidden", FakeHttpd::Status.c_str());
    }
  }
}

TEST_CASE("The portal's page, the dev server and non-browsers reach state-changing routes", "[portal][origin]")
{
  FakeHttpd::Reset();
  for (int method : {HTTP_POST, HTTP_PUT, HTTP_DELETE}) {
    TEST_ASSERT_TRUE(reaches(method, nullptr));
    TEST_ASSERT_TRUE(reaches(method, "http://4.3.2.1"));
    TEST_ASSERT_TRUE(reaches(method, "http://localhost:5173"));
    TEST_ASSERT_TRUE(reaches(method, "http://127.0.0.1"));
  }
}

TEST_CASE("Reads don't need a matching Origin, but do need our host", "[portal][origin]")
{
  FakeHttpd::Reset();
  TEST_ASSERT_TRUE(reaches(HTTP_GET, "http://evil.example"));
  TEST_ASSERT_TRUE(reaches(HTTP_HEAD, "null"));
  FakeHttpd::ForeignHost = true;
  TEST_ASSERT_FALSE(reaches(HTTP_GET, nullptr));
  TEST_ASSERT_FALSE(reaches(HTTP_POST, nullptr));
  TEST_ASSERT_EQUAL_STRING("302 Found", FakeHttpd::Status.c_str());
}
