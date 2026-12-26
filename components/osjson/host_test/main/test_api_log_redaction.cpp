// A response the firmware can't use is logged by field, type and length. Its text must stay out of the log: it carries
// auth tokens and shocker IDs, and error lines are kept for diagnostics uploads.
#include "unity.h"

#include "Logging.h"
#include "serialization/JsonAPI.h"
#include "json/Json.h"

#include <string>
#include <string_view>

using namespace OpenShock;
using namespace OpenShock::Serialization;

namespace {
  // Parses `json` with `parser`, which must refuse it, and returns what was logged.
  template<typename Parser>
  std::string logOfRejected(Parser parser, std::string_view json)
  {
    JSON::JsonDocument doc;
    TEST_ASSERT_TRUE_MESSAGE(doc.parse(json), json.data());
    LogCapture::text.clear();
    TEST_ASSERT_FALSE_MESSAGE(parser(200, doc.root()).has_value(), json.data());
    TEST_ASSERT_FALSE_MESSAGE(LogCapture::text.empty(), "a rejected response must be logged");
    TEST_ASSERT_EQUAL_MESSAGE(std::string::npos, LogCapture::text.find("SENTINEL"), LogCapture::text.c_str());
    TEST_ASSERT_EQUAL_MESSAGE(std::string::npos, LogCapture::text.find("54321"), LogCapture::text.c_str());
    return LogCapture::text;
  }
}  // namespace

TEST_CASE("A malformed account link response never logs the token", "[json_api][redaction]")
{
  std::string log = logOfRejected(JsonAPI::ParseAccountLinkJsonResponse, R"({"data":{"token":"SENTINEL"}})");
  TEST_ASSERT_NOT_EQUAL(std::string::npos, log.find("'data' is not a string"));
  TEST_ASSERT_NOT_EQUAL(std::string::npos, log.find("got object, 20 bytes"));

  logOfRejected(JsonAPI::ParseAccountLinkJsonResponse, R"(["SENTINEL"])");
  logOfRejected(JsonAPI::ParseAccountLinkJsonResponse, R"({"token":"SENTINEL"})");
}

TEST_CASE("A malformed hub info response never logs IDs, names or RF IDs", "[json_api][redaction]")
{
  for (const char* json :
       {
         R"(["SENTINEL"])",
         R"({"data":"SENTINEL"})",
         R"({"data":{"id":["SENTINEL"],"name":"SENTINEL","shockers":[]}})",
         R"({"data":{"id":"SENTINEL","name":{"x":"SENTINEL"},"shockers":[]}})",
         R"({"data":{"id":"SENTINEL","name":"SENTINEL","shockers":"SENTINEL"}})",
         R"({"data":{"id":"SENTINEL","name":"","shockers":[]}})",
         R"({"data":{"id":"SENTINEL","name":"SENTINEL","shockers":[{"id":{"x":"SENTINEL"},"rfId":54321,"model":"petrainer"}]}})",
         R"({"data":{"id":"SENTINEL","name":"SENTINEL","shockers":[{"id":"","rfId":54321,"model":"petrainer"}]}})",
         R"({"data":{"id":"SENTINEL","name":"SENTINEL","shockers":[{"id":"SENTINEL","rfId":"54321","model":"petrainer"}]}})",
         R"({"data":{"id":"SENTINEL","name":"SENTINEL","shockers":[{"id":"SENTINEL","rfId":5432100,"model":"petrainer"}]}})",
         R"({"data":{"id":"SENTINEL","name":"SENTINEL","shockers":[{"id":"SENTINEL","rfId":54321,"model":["SENTINEL"]}]}})",
         R"({"data":{"id":"SENTINEL","name":"SENTINEL","shockers":[{"id":"SENTINEL","rfId":54321,"model":""}]}})",
       })
  {
    logOfRejected(JsonAPI::ParseHubInfoJsonResponse, json);
  }

  JSON::JsonDocument doc;
  TEST_ASSERT_TRUE(doc.parse(R"({"data":{"id":"SENTINEL","name":"SENTINEL","shockers":[{"id":"SENTINEL","rfId":54321,"model":"SENTINEL"}]}})"));
  LogCapture::text.clear();
  auto info = JsonAPI::ParseHubInfoJsonResponse(200, doc.root());
  TEST_ASSERT_TRUE(info.has_value());
  TEST_ASSERT_TRUE(info->shockers.empty());
  TEST_ASSERT_EQUAL(std::string::npos, LogCapture::text.find("SENTINEL"));
  TEST_ASSERT_NOT_EQUAL(std::string::npos, LogCapture::text.find("got string, 8 bytes"));
}

TEST_CASE("Malformed version and gateway responses never log their contents", "[json_api][redaction]")
{
  logOfRejected(JsonAPI::ParseBackendVersionJsonResponse, R"({"data":{"version":"SENTINEL","commit":["SENTINEL"]}})");
  logOfRejected(JsonAPI::ParseAssignLcgJsonResponse, R"({"host":"SENTINEL","path":"SENTINEL","port":54321})");
  logOfRejected(JsonAPI::ParseAssignLcgJsonResponse, R"({"host":"SENTINEL","path":"SENTINEL","country":"SENTINEL","port":5432100})");
}
