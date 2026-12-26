// Query strings and form bodies as the portal's API reads them.
#include "unity.h"

#include "captiveportal/HttpParams.h"

#include <string>
#include <string_view>

using namespace OpenShock::CaptivePortal;
using namespace std::string_view_literals;

static void AssertParam(std::string_view expected, std::string_view params, std::string_view key)
{
  auto value = getParam(params, key);
  TEST_ASSERT_TRUE(value.has_value());
  TEST_ASSERT_TRUE(*value == expected);
}

static void AssertError(ParamError expected, std::string_view params, std::string_view key)
{
  auto value = getParam(params, key);
  TEST_ASSERT_FALSE(value.has_value());
  TEST_ASSERT_TRUE(value.error() == expected);
}

TEST_CASE("Parameters are found and decoded", "[captive_portal][params]")
{
  AssertParam("My Net", "ssid=My+Net&password=a%26b%3Dc", "ssid");
  AssertParam("a&b=c", "ssid=My+Net&password=a%26b%3Dc", "password");
  AssertParam("1", "SSID=x&Connect=1", "connect");
  AssertParam("", "ssid=&x=1", "ssid");
  AssertParam("", "ssid", "ssid");
  AssertParam("a=b", "k=a=b", "k");
  AssertParam("first", "k=first&k=second", "k");
}

TEST_CASE("A stray percent sign is kept as it is", "[captive_portal][params]")
{
  AssertParam("100%", "k=100%", "k");
  AssertParam("%zz%4", "k=%zz%4", "k");
}

TEST_CASE("A missing parameter is not an invalid one", "[captive_portal][params]")
{
  AssertError(ParamError::Missing, "", "k");
  AssertError(ParamError::Missing, "kk=1&x=k", "k");
}

TEST_CASE("NUL bytes are refused, encoded and literal", "[captive_portal][params]")
{
  AssertError(ParamError::Invalid, "k=ab%00cd", "k");
  AssertError(ParamError::Invalid, "k=ab\0cd"sv, "k");
}

TEST_CASE("A long value is returned whole", "[captive_portal][params]")
{
  // Values past 255 encoded bytes used to be reported as missing: the network was then saved without a password
  const std::string password(300, 'p');
  AssertParam(password, "ssid=x&password=" + password + "&connect=1", "password");
  AssertParam("1", "ssid=x&password=" + password + "&connect=1", "connect");
}

TEST_CASE("An optional parameter fails only when present and invalid", "[captive_portal][params]")
{
  std::optional<std::string> out = "old";
  TEST_ASSERT_TRUE(getOptionalParam("a=1", "k", out));
  TEST_ASSERT_FALSE(out.has_value());
  TEST_ASSERT_TRUE(getOptionalParam("k=1", "k", out));
  TEST_ASSERT_TRUE(out == "1");
  TEST_ASSERT_FALSE(getOptionalParam("k=%00", "k", out));
  TEST_ASSERT_FALSE(out.has_value());
}

TEST_CASE("Booleans", "[captive_portal][params]")
{
  TEST_ASSERT_TRUE(parseBool("1") == true);
  TEST_ASSERT_TRUE(parseBool("true") == true);
  TEST_ASSERT_TRUE(parseBool("0") == false);
  TEST_ASSERT_TRUE(parseBool("false") == false);
  TEST_ASSERT_FALSE(parseBool("2").has_value());
  TEST_ASSERT_FALSE(parseBool("").has_value());
}
