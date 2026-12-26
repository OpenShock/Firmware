// What goes to, and comes from, the backend when linking and verifying the hub.
#include "unity.h"

#include "LinkCode.h"
#include "serialization/JsonAPI.h"

#include <string>

using namespace OpenShock;

TEST_CASE("Link codes are letters and digits only", "[core][gateway]")
{
  TEST_ASSERT_TRUE(LinkCode::HasValidCharacters("123456"));
  TEST_ASSERT_TRUE(LinkCode::HasValidCharacters("aZ09bY"));
  for (const char* code :
       {"ab/../",
        "12?456",
        "12#456",
        "12%456",
        "12 456",
        "12\n456",
        "12\xc3\xa9"
        "56"})
  {
    TEST_ASSERT_FALSE_MESSAGE(LinkCode::HasValidCharacters(code), code);
  }
}

static std::optional<Serialization::JsonAPI::HubInfoResponse> ParseHubInfo(const std::string& shockers)
{
  const std::string json = R"({"data":{"id":"hub","name":"Hub","shockers":[)" + shockers + "]}}";
  JSON::JsonDocument doc;
  TEST_ASSERT_TRUE(doc.parse(json));
  return Serialization::JsonAPI::ParseHubInfoJsonResponse(200, doc.root());
}

TEST_CASE("An unknown shocker model does not fail the hub info", "[core][gateway]")
{
  auto info = ParseHubInfo(R"({"id":"a","rfId":1,"model":"FutureModel"},{"id":"b","rfId":2,"model":"CaiXianlin"})");
  TEST_ASSERT_TRUE(info.has_value());
  TEST_ASSERT_EQUAL(1, info->shockers.size());
  TEST_ASSERT_EQUAL_STRING("b", info->shockers[0].id.c_str());
}

TEST_CASE("A malformed shocker still fails the hub info", "[core][gateway]")
{
  TEST_ASSERT_FALSE(ParseHubInfo(R"({"id":"a","rfId":70000,"model":"CaiXianlin"})").has_value());
  TEST_ASSERT_FALSE(ParseHubInfo(R"({"id":"a","rfId":1,"model":5})").has_value());
}
