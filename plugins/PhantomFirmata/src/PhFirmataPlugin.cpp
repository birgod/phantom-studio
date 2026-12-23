#include "PhFirmataPlugin.hpp"

#include "PhFirmataBoardResource.hpp"

bool PhFirmataPlugin::initialize() {
  if (_initialized)
    return false;
  // The board is a reflected device type: "New Asset" offers it as soon as
  // this module is loaded.
  _initialized = true;
  return true;
}

void PhFirmataPlugin::finalize() {
  if (!_initialized)
    return;
  // The handles are this module's code, which is unmapped after this.
  PhPinHeaderResource::closeAll([](PhPinHeaderResource &header) {
    return dynamic_cast<PhFirmataBoardResource *>(&header) != nullptr;
  });
  _initialized = false;
}
