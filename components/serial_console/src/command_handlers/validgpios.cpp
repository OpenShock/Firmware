#include "serial_console/command_handlers/common.h"

#include "Chipset.h"
#include "PinOwnership.h"

#include <string>

static void handleValidGpiosCommand(std::string_view arg, bool isAutomated)
{
  using namespace OpenShock::PinOwnership;
  auto pins = OpenShock::GetValidGPIOPins();
  if (!arg.empty()) {
    if (arg != "rf" && arg != "estop") {
      SERPR_ERROR("Expected rf or estop");
      return;
    }
    const auto role   = arg == "rf" ? Role::RfTx : Role::EStop;
    const auto owners = Read();
    for (std::size_t i = 0; i < pins.size(); ++i) {
      pins[i] = owners.Check(role, static_cast<gpio_num_t>(i)) == Status::Available;
    }
  }

  std::string buffer;
  buffer.reserve(pins.count() * 4);

  for (std::size_t i = 0; i < pins.size(); i++) {
    if (pins[i]) {
      buffer.append(std::to_string(i));
      buffer.append(",");
    }
  }

  if (!buffer.empty()) {
    buffer.pop_back();
  }

  SERPR_RESPONSE("ValidGPIOs|%s", buffer.c_str());
}

OpenShock::SerialCmds::CommandGroup OpenShock::SerialCmds::CommandHandlers::ValidGpiosHandler()
{
  auto group = OpenShock::SerialCmds::CommandGroup("validgpios");

  group.addCommand("List all chip and board capable GPIO pins", handleValidGpiosCommand);
  auto& available = group.addCommand("List GPIO pins available for a specific function", handleValidGpiosCommand);
  available.addArgument("role", "rf or estop", "rf");

  return group;
}
