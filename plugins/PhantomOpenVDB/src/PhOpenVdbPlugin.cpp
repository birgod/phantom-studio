#include "PhOpenVdbPlugin.hpp"

#include <openvdb/openvdb.h>

// In PhOpenVdbModule.cpp.
void phOpenVdbPinModule();

bool PhOpenVdbPlugin::initialize() {
  phOpenVdbPinModule();
  openvdb::initialize();
  return true;
}

void PhOpenVdbPlugin::finalize() { openvdb::uninitialize(); }

PH_REGISTER_PLUGIN(PhOpenVdbPlugin)
