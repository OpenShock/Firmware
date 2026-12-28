#pragma once

#include "serial_console/command_handlers/CommandEntry.h"

#include <sdkconfig.h>

#include <vector>

namespace OpenShock::SerialCmds::CommandHandlers {
  OpenShock::SerialCmds::CommandGroup VersionHandler();
  OpenShock::SerialCmds::CommandGroup RestartHandler();
  OpenShock::SerialCmds::CommandGroup SysInfoHandler();
  OpenShock::SerialCmds::CommandGroup EchoHandler();
  OpenShock::SerialCmds::CommandGroup ValidGpiosHandler();
  OpenShock::SerialCmds::CommandGroup RfTxPinHandler();
  OpenShock::SerialCmds::CommandGroup EStopHandler();
  OpenShock::SerialCmds::CommandGroup DomainHandler();
  OpenShock::SerialCmds::CommandGroup AuthTokenHandler();
  OpenShock::SerialCmds::CommandGroup HostnameHandler();
  OpenShock::SerialCmds::CommandGroup NetworksHandler();
  OpenShock::SerialCmds::CommandGroup WiFiHandler();
  OpenShock::SerialCmds::CommandGroup AccessPointHandler();
  OpenShock::SerialCmds::CommandGroup KeepAliveHandler();
  OpenShock::SerialCmds::CommandGroup JsonConfigHandler();
  OpenShock::SerialCmds::CommandGroup RfTransmitHandler();
  OpenShock::SerialCmds::CommandGroup FactoryResetHandler();
  OpenShock::SerialCmds::CommandGroup LedTestHandler();
#if CONFIG_OPENSHOCK_DIAG
  OpenShock::SerialCmds::CommandGroup DiagHandler();
#endif
#if CONFIG_OPENSHOCK_DIAG_SDCARD
  OpenShock::SerialCmds::CommandGroup SdCardHandler();
#endif

  inline std::vector<OpenShock::SerialCmds::CommandGroup> AllCommandHandlers()
  {
    // clang-format off: one command group per line
    return {
      VersionHandler(),
      RestartHandler(),
      SysInfoHandler(),
      EchoHandler(),
      ValidGpiosHandler(),
      RfTxPinHandler(),
      EStopHandler(),
      DomainHandler(),
      AuthTokenHandler(),
      HostnameHandler(),
      NetworksHandler(),
      WiFiHandler(),
      AccessPointHandler(),
      KeepAliveHandler(),
      JsonConfigHandler(),
      RfTransmitHandler(),
      FactoryResetHandler(),
      LedTestHandler(),
#if CONFIG_OPENSHOCK_DIAG
      DiagHandler(),
#endif
#if CONFIG_OPENSHOCK_DIAG_SDCARD
      SdCardHandler(),
#endif
    };
    // clang-format on
  }
}  // namespace OpenShock::SerialCmds::CommandHandlers
