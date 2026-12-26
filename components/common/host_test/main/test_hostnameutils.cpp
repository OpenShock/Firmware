#include "unity.h"

#include "util/HostnameUtils.h"

using OpenShock::HostnameUtils::IsValid;

TEST_CASE("HostnameUtils accepts RFC 1123 labels only", "[common][hostname]")
{
  TEST_ASSERT_TRUE(IsValid("a"));
  TEST_ASSERT_TRUE(IsValid("OpenShock-2"));
  TEST_ASSERT_TRUE(IsValid("0"));
  TEST_ASSERT_TRUE(IsValid("12345678901234567890123456789012"));

  TEST_ASSERT_FALSE(IsValid(""));
  TEST_ASSERT_FALSE(IsValid("123456789012345678901234567890123"));
  TEST_ASSERT_FALSE(IsValid("-a"));
  TEST_ASSERT_FALSE(IsValid("a-"));
  TEST_ASSERT_FALSE(IsValid("a.b"));
  TEST_ASSERT_FALSE(IsValid("a_b"));
  TEST_ASSERT_FALSE(IsValid("a b"));
}
