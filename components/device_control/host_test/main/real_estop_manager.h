#pragma once

// The real EStopManager, for its own tests. The rest of the suite uses the fake OpenShock::EStopManager in host_fakes.cpp
// (HostFake::EStopped), so this one is compiled under another name.
#define EStopManager RealEStopManager
#include "estop/EStopManager.h"
