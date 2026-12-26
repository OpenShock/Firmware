// Compiles the real EStopManager.cpp as OpenShock::RealEStopManager, so its task and setters can be tested in the same
// binary as CommandHandler and RFTransmitter, whose tests need the fake EStopManager from host_fakes.cpp.
#define EStopManager RealEStopManager
#include "../../src/EStopManager.cpp"
