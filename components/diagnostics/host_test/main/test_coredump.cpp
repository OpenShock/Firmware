#include "unity.h"

#include "Coredump.h"
#include "fakes.h"

using namespace OpenShock::Diagnostics;

TEST_CASE("A crash dump that can't be read is kept", "[coredump]")
{
  for (esp_err_t err : {ESP_FAIL, ESP_ERR_TIMEOUT, ESP_ERR_NO_MEM, ESP_ERR_INVALID_STATE}) {
    Fakes::g                = {};
    Fakes::g.dump           = "dump";
    Fakes::g.dumpCheckError = err;
    auto image              = Coredump::Find();
    TEST_ASSERT_FALSE(image.has_value());
    TEST_ASSERT_TRUE(image.error() == Coredump::FindError::ReadFailed);
    TEST_ASSERT_EQUAL_INT(0, Fakes::g.dumpErases);

    // The next look, once flash reads again, finds it
    Fakes::g.dumpCheckError = ESP_OK;
    TEST_ASSERT_TRUE(Coredump::Find().has_value());

    Fakes::g.dumpGetError = err;
    image                 = Coredump::Find();
    TEST_ASSERT_FALSE(image.has_value());
    TEST_ASSERT_TRUE(image.error() == Coredump::FindError::ReadFailed);
    TEST_ASSERT_EQUAL_INT(0, Fakes::g.dumpErases);
  }
}

TEST_CASE("A crash dump with a wrong checksum or size is erased", "[coredump]")
{
  for (esp_err_t err : {ESP_ERR_INVALID_CRC, ESP_ERR_INVALID_SIZE}) {
    Fakes::g                = {};
    Fakes::g.dump           = "dump";
    Fakes::g.dumpCheckError = err;
    auto image              = Coredump::Find();
    TEST_ASSERT_FALSE(image.has_value());
    TEST_ASSERT_TRUE(image.error() == Coredump::FindError::NotStored);
    TEST_ASSERT_EQUAL_INT(1, Fakes::g.dumpErases);
  }
}

TEST_CASE("Clearing the crash dump erases a damaged one and skips a blank partition", "[coredump]")
{
  Fakes::g = {};
  TEST_ASSERT_TRUE(Coredump::Clear());
  TEST_ASSERT_EQUAL_INT(0, Fakes::g.dumpErases);

  Fakes::g.dumpGetError = ESP_ERR_INVALID_SIZE;
  TEST_ASSERT_TRUE(Coredump::Clear());
  TEST_ASSERT_EQUAL_INT(1, Fakes::g.dumpErases);
}
