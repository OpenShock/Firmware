#include "Chipset.h"

const char* const TAG = "Board";

#include "BoardDescriptor.h"
#include "Logging.h"
#include "OpenShock.h"

#include <cstring>
#include <iterator>

using namespace OpenShock;

namespace {
  bool checkPin(const char* name, int8_t pin, bool (*isValid)(int8_t))
  {
    if (pin == OPENSHOCK_GPIO_INVALID || isValid(pin)) return true;
    OS_LOGE(TAG, "%s is GPIO %hhi, which is not usable for it on this chip and board", name, pin);
    return false;
  }

  bool checkEthernet(const BoardDescriptor& desc)
  {
    if (!CHIP_HAS_EMAC) {
      OS_LOGE(TAG, "The board has an Ethernet PHY, but this chip has no internal EMAC to drive it");
      return false;
    }

    bool ok = true;
    if (desc.ethPhy != OPENSHOCK_BOARD_ETH_PHY_LAN8720) {
      OS_LOGE(TAG, "Unsupported Ethernet PHY type %u", desc.ethPhy);
      ok = false;
    }
    if (desc.ethPhyAddr < -1 || desc.ethPhyAddr > 31) {
      OS_LOGE(TAG, "Ethernet PHY address %hhi is not -1 (auto) or 0-31", desc.ethPhyAddr);
      ok = false;
    }
    if (desc.ethMdcGpio == OPENSHOCK_GPIO_INVALID || desc.ethMdioGpio == OPENSHOCK_GPIO_INVALID) {
      OS_LOGE(TAG, "The Ethernet PHY needs both an MDC and an MDIO pin");
      ok = false;
    }
    return ok;
  }
}  // namespace

bool OpenShock::ValidateBoardDescriptor()
{
  const BoardDescriptor& desc = Board::Get();

  bool ok = Board::IsStamped();

  if (std::strcmp(desc.chip, OPENSHOCK_FW_CHIP) != 0) {
    OS_LOGE(TAG, "Descriptor says chip %s but this firmware was built for " OPENSHOCK_FW_CHIP, desc.chip);
    ok = false;
  }

  // Without a PHY the Ethernet fields mean nothing (they are stamped as zero, not -1).
  const bool hasEthernet = desc.ethPhy != OPENSHOCK_BOARD_ETH_PHY_NONE;
  const auto ethPin      = [hasEthernet](int8_t pin) -> int8_t {
    return hasEthernet ? pin : OPENSHOCK_GPIO_INVALID;
  };
  if (hasEthernet) ok &= checkEthernet(desc);

  const struct {
    const char* name;
    int8_t pin;
    bool (*isValid)(int8_t);
  } pins[] = {
    {             "RF TX pin",             desc.rfTxGpio,      IsValidOutputPin},
    {            "E-Stop pin",            desc.estopGpio,       IsValidInputPin},
    {               "LED pin",              desc.ledGpio,      IsValidOutputPin},
    {           "WS2812B pin",          desc.ws2812bGpio,      IsValidOutputPin},
    {      "Ethernet MDC pin",   ethPin(desc.ethMdcGpio), IsValidEthernetPhyPin},
    {     "Ethernet MDIO pin",  ethPin(desc.ethMdioGpio), IsValidEthernetPhyPin},
    {"Ethernet PHY power pin", ethPin(desc.ethPowerGpio), IsValidEthernetPhyPin},
  };

  for (const auto& p : pins) {
    ok &= checkPin(p.name, p.pin, p.isValid);
  }

  // Each assigned pin must be its own GPIO. Two features on one pin - the RF output driving the E-Stop input, say -
  // is a wiring error the stamp should never encode, and nothing downstream checks it at boot.
  for (std::size_t i = 0; i < std::size(pins); i++) {
    if (pins[i].pin == OPENSHOCK_GPIO_INVALID) continue;
    for (std::size_t j = i + 1; j < std::size(pins); j++) {
      if (pins[j].pin == pins[i].pin) {
        OS_LOGE(TAG, "%s and %s are both GPIO %hhi", pins[i].name, pins[j].name, pins[i].pin);
        ok = false;
      }
    }
  }

  return ok;
}
