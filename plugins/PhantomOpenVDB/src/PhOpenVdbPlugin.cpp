#include "PhOpenVdbPlugin.hpp"

#include <openvdb/openvdb.h>

bool PhOpenVdbPlugin::initialize() {
  openvdb::initialize();
  return true;
}

void PhOpenVdbPlugin::finalize() { openvdb::uninitialize(); }

PH_REGISTER_PLUGIN(PhOpenVdbPlugin)
