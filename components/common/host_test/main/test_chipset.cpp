// The pin rules on the test board's chip, a classic ESP32 without bypasses.
#include "unity.h"

#include "Chipset.h"

#include <algorithm>

using namespace OpenShock;

TEST_CASE("Chipset only offers usable pins", "[common][chipset]")
{
  for (int8_t pin : {4, 13, 14, 25, 27, 32, 33}) {
    TEST_ASSERT_TRUE(IsValidInputPin(pin));
    TEST_ASSERT_TRUE(IsValidOutputPin(pin));
    TEST_ASSERT_TRUE(HasInternalPullUp(pin));
  }
  for (int8_t pin : {-1, 0, 1, 2, 3, 5, 6, 11, 12, 15, 16, 17, 24, 28, 40, 99}) {
    TEST_ASSERT_FALSE(IsValidInputPin(pin));
    TEST_ASSERT_FALSE(IsValidOutputPin(pin));
    // This chip has no pins earlier releases offered by mistake
    TEST_ASSERT_FALSE(IsValidSavedInputPin(pin));
    TEST_ASSERT_FALSE(IsValidSavedOutputPin(pin));
  }
}

TEST_CASE("Chipset knows the ESP32's input-only pins have no pull-up", "[common][chipset]")
{
  for (int8_t pin = 34; pin <= 39; pin++) {
    TEST_ASSERT_TRUE(IsValidInputPin(pin));
    TEST_ASSERT_FALSE(IsValidOutputPin(pin));
    TEST_ASSERT_FALSE(HasInternalPullUp(pin));
  }

  auto outputs = GetValidOutputPinsVector();
  TEST_ASSERT_TRUE(std::find(outputs.begin(), outputs.end(), 4) != outputs.end());
  TEST_ASSERT_TRUE(std::find(outputs.begin(), outputs.end(), 34) == outputs.end());
}
