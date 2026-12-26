#include "unity.h"

#include "UrlParts.h"

#include <string>

namespace Url = OpenShock::HTTP::Url;

static void ExpectHost(const char* host, const char* port, std::string_view url)
{
  TEST_ASSERT_EQUAL_STRING(host, std::string(Url::Host(url)).c_str());
  TEST_ASSERT_EQUAL_STRING(port, std::string(Url::Port(url)).c_str());
}

TEST_CASE("Host and port of a URL", "[http]")
{
  ExpectHost("api.example.com", "443", "https://api.example.com/path");
  ExpectHost("api.example.com", "8443", "https://api.example.com:8443/path:9");
  ExpectHost("api.example.com", "80", "http://api.example.com?at=1:2");
  ExpectHost("[::1]", "8080", "http://[::1]:8080/x");
  ExpectHost("[2001:db8::1]", "443", "https://[2001:db8::1]/x");
  ExpectHost("", "80", "");
}

TEST_CASE("A connection is only reused for its own origin", "[http]")
{
  TEST_ASSERT_TRUE(Url::SameOrigin("https://a.example/x", "https://a.example:443/y"));
  TEST_ASSERT_TRUE(Url::SameOrigin("HTTPS://a.example/x", "https://a.example/y"));
  TEST_ASSERT_FALSE(Url::SameOrigin("https://a.example/x", "http://a.example/x"));
  TEST_ASSERT_FALSE(Url::SameOrigin("https://a.example/x", "http://a.example:443/x"));
  TEST_ASSERT_FALSE(Url::SameOrigin("https://a.example/x", "https://b.example/x"));
  TEST_ASSERT_FALSE(Url::SameOrigin("https://a.example/x", "https://a.example:8443/x"));
}
