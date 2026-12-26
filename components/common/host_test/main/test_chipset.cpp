// Chipset.h's pin rules and ValidateBoardDescriptor() at runtime, on ESP32 boards with and without an Ethernet PHY.
// The per-chip reserved pins are checked in chip_tables.cpp.
#include "unity.h"

#include "Chipset.h"
#include "TestBoard.h"

#include <cstdint>

using namespace OpenShock;
using HostTest::ScopedBoard;

namespace {
  // EST-PoE-32's pins (boards/EST-PoE-32.defaults)
  BoardDescriptor ethernetBoard()
  {
    BoardDescriptor desc = Board::Defaults("Ethernet", "ESP32");
    desc.rfTxGpio        = 32;
    desc.estopGpio       = 33;
    desc.ledGpio         = 2;
    desc.gpioBypassMask  = 1ull << 2;
    desc.ethPhy          = OPENSHOCK_BOARD_ETH_PHY_LAN8720;
    desc.ethPhyAddr      = 0;
    desc.ethPowerGpio    = 12;
    desc.ethMdcGpio      = 23;
    desc.ethMdioGpio     = 18;
    return desc;
  }

  bool validates(const BoardDescriptor& desc)
  {
    ScopedBoard board(desc);
    return ValidateBoardDescriptor();
  }
}  // namespace

TEST_CASE("Pin rules without a PHY refuse strapping, flash and missing pins", "[chipset]")
{
  TEST_ASSERT_TRUE(ValidateBoardDescriptor());
  for (int8_t pin : {4, 13, 14, 18, 19, 21, 22, 23, 25, 26, 27, 32, 33}) {
    TEST_ASSERT_TRUE(IsValidInputPin(pin));
    TEST_ASSERT_TRUE(IsValidOutputPin(pin));
  }
  for (int8_t pin : {34, 39}) {  // Input only
    TEST_ASSERT_TRUE(IsValidInputPin(pin));
    TEST_ASSERT_FALSE(IsValidOutputPin(pin));
  }
  for (int8_t pin : {-128, -1, 0, 2, 6, 12, 17, 24, 28, 40, 127}) {
    TEST_ASSERT_FALSE(IsValidInputPin(pin));
    TEST_ASSERT_FALSE(IsValidOutputPin(pin));
    TEST_ASSERT_FALSE(IsEthernetGPIO(pin));
  }
}

TEST_CASE("A bypass opens a chip-unsafe pin, but not one the chip lacks", "[chipset]")
{
  BoardDescriptor desc = Board::Defaults("Bypass", "ESP32");
  desc.gpioBypassMask  = (1ull << 17) | (1ull << 24);
  ScopedBoard board(desc);
  TEST_ASSERT_TRUE(IsValidOutputPin(17));
  TEST_ASSERT_FALSE(IsValidOutputPin(24));
  TEST_ASSERT_FALSE(IsValidOutputPin(16));
}

TEST_CASE("A board with a PHY reserves the RMII, clock, MDC, MDIO and power pins", "[chipset]")
{
  BoardDescriptor desc = ethernetBoard();
  desc.gpioBypassMask  = ~0ull;  // No bypass may hand out a pin the PHY uses
  ScopedBoard board(desc);

  for (int8_t pin : {12, 17, 18, 19, 21, 22, 23, 25, 26, 27}) {
    TEST_ASSERT_TRUE(IsEthernetGPIO(pin));
    TEST_ASSERT_FALSE(IsValidInputPin(pin));
    TEST_ASSERT_FALSE(IsValidOutputPin(pin));
  }
  for (int8_t pin : {-1, 0, 2, 4, 5, 13, 14, 15, 16, 32, 33, 34}) {
    TEST_ASSERT_FALSE(IsEthernetGPIO(pin));
  }
  TEST_ASSERT_TRUE(IsValidOutputPin(32));
}

TEST_CASE("A PHY without a power pin does not reserve one", "[chipset]")
{
  BoardDescriptor desc = ethernetBoard();
  desc.ethPowerGpio    = -1;
  ScopedBoard board(desc);
  TEST_ASSERT_TRUE(ValidateBoardDescriptor());
  TEST_ASSERT_FALSE(IsEthernetGPIO(12));
  TEST_ASSERT_FALSE(IsEthernetGPIO(-1));
}

TEST_CASE("ValidateBoardDescriptor rejects wiring mistakes", "[chipset]")
{
  TEST_ASSERT_TRUE(validates(ethernetBoard()));

  const struct {
    const char* name;
    void (*mutate)(BoardDescriptor&);
  } cases[] = {
    {                    "wrong chip",                               [](BoardDescriptor& d) { d.chip[0] = 'X'; }},
    {          "RF TX on a flash pin",                                [](BoardDescriptor& d) { d.rfTxGpio = 6; }},
    {  "RF TX and E-Stop share a pin",                      [](BoardDescriptor& d) { d.estopGpio = d.rfTxGpio; }},
    {              "unknown PHY type",                                  [](BoardDescriptor& d) { d.ethPhy = 2; }},
    {      "PHY address out of range",                             [](BoardDescriptor& d) { d.ethPhyAddr = 32; }},
    {                        "no MDC",                             [](BoardDescriptor& d) { d.ethMdcGpio = -1; }},
    {                       "no MDIO",                            [](BoardDescriptor& d) { d.ethMdioGpio = -1; }},
    {      "MDC and MDIO share a pin",                  [](BoardDescriptor& d) { d.ethMdcGpio = d.ethMdioGpio; }},
    { "MDC and PHY power share a pin",                 [](BoardDescriptor& d) { d.ethMdcGpio = d.ethPowerGpio; }},
    {      "MDC on an input-only pin",                             [](BoardDescriptor& d) { d.ethMdcGpio = 34; }},
    {           "MDIO on a flash pin",                             [](BoardDescriptor& d) { d.ethMdioGpio = 7; }},
    { "PHY power on an RMII data pin",                           [](BoardDescriptor& d) { d.ethPowerGpio = 21; }},
    {   "PHY power on the RMII clock",                           [](BoardDescriptor& d) { d.ethPowerGpio = 17; }},
    {         "RF TX on the MDIO pin",                    [](BoardDescriptor& d) { d.rfTxGpio = d.ethMdioGpio; }},
    {"LED on the bypassed RMII clock", [](BoardDescriptor& d) { d.ledGpio = 17, d.gpioBypassMask = 1ull << 17; }},
  };
  for (const auto& c : cases) {
    BoardDescriptor desc = ethernetBoard();
    c.mutate(desc);
    TEST_ASSERT_FALSE_MESSAGE(validates(desc), c.name);
  }

  ScopedBoard unstamped(Board::Defaults("UNSTAMPED", "ESP32"), false);
  TEST_ASSERT_FALSE(ValidateBoardDescriptor());
}

TEST_CASE("Ethernet fields are ignored on a board without a PHY", "[chipset]")
{
  // All zero, which is what the stamper writes for such a board.
  BoardDescriptor desc = ethernetBoard();
  desc.ethPhy          = OPENSHOCK_BOARD_ETH_PHY_NONE;
  desc.ethMdcGpio      = 0;
  desc.ethMdioGpio     = 0;
  desc.ethPowerGpio    = 0;
  TEST_ASSERT_TRUE(validates(desc));
}
