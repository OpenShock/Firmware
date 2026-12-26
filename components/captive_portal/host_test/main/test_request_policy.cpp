// Which requests the portal takes for its own: the Host and Origin header rules.
#include "unity.h"

#include "captiveportal/OriginPolicy.h"
#include "rfc8908/HostPolicy.h"

using OpenShock::CaptivePortal::IsAllowedOriginValue;
using OpenShock::RFC8908::IsForeignHostValue;

TEST_CASE("Only IP literals are our own host", "[captive_portal][host]")
{
  TEST_ASSERT_FALSE(IsForeignHostValue("4.3.2.1"));
  TEST_ASSERT_FALSE(IsForeignHostValue("4.3.2.1:80"));
  TEST_ASSERT_FALSE(IsForeignHostValue("[::1]:80"));

  TEST_ASSERT_TRUE(IsForeignHostValue("captive.apple.com"));
  TEST_ASSERT_TRUE(IsForeignHostValue("4.3.2.1.evil.example"));
  TEST_ASSERT_TRUE(IsForeignHostValue("evil.example:80"));
  TEST_ASSERT_TRUE(IsForeignHostValue("localhost"));
  TEST_ASSERT_TRUE(IsForeignHostValue("4.3.2"));
  TEST_ASSERT_TRUE(IsForeignHostValue(""));
}

TEST_CASE("The portal's own origin and loopback are allowed", "[captive_portal][origin]")
{
  TEST_ASSERT_TRUE(IsAllowedOriginValue("http://4.3.2.1", "4.3.2.1"));
  TEST_ASSERT_TRUE(IsAllowedOriginValue("http://4.3.2.1:8080", "4.3.2.1:8080"));
  TEST_ASSERT_TRUE(IsAllowedOriginValue("http://localhost:5173", "4.3.2.1"));
  TEST_ASSERT_TRUE(IsAllowedOriginValue("http://127.0.0.1", "4.3.2.1"));
}

TEST_CASE("Other origins are refused", "[captive_portal][origin]")
{
  TEST_ASSERT_FALSE(IsAllowedOriginValue("http://evil.example", "4.3.2.1"));
  TEST_ASSERT_FALSE(IsAllowedOriginValue("null", "4.3.2.1"));
  TEST_ASSERT_FALSE(IsAllowedOriginValue("", "4.3.2.1"));
  TEST_ASSERT_FALSE(IsAllowedOriginValue("https://4.3.2.1", "4.3.2.1"));
  TEST_ASSERT_FALSE(IsAllowedOriginValue("http://4.3.2.1:8080", "4.3.2.1"));
  TEST_ASSERT_FALSE(IsAllowedOriginValue("http://4.3.2.10", "4.3.2.1"));
  TEST_ASSERT_FALSE(IsAllowedOriginValue("http://4.3.2.1.evil.example", "4.3.2.1"));
  TEST_ASSERT_FALSE(IsAllowedOriginValue("http://localhost.evil.example", "4.3.2.1"));
  TEST_ASSERT_FALSE(IsAllowedOriginValue("http://", ""));  // No Host header to compare with
  TEST_ASSERT_FALSE(IsAllowedOriginValue("http://4.3.2.1", ""));
}
