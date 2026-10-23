#include "PhRfidChipPlugin.hpp"
#include "PhRfidChipDevices.hpp"
#include <PhReflection.hpp>

bool PhRfidChipPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to register by hand: the reader devices are reflected types, so
  // the asset browser offers them and every RFID node takes them as soon as
  // this module is loaded.
  _initialized = true;
  return true;
}

void PhRfidChipPlugin::finalize() {
  if (!_initialized)
    return;
  // The reader threads run this module's code -- the handles, the finders --
  // and it is unmapped right after this returns.
  PhRfidReaderResource::stopAll([](PhRfidReaderResource &reader) {
    return dynamic_cast<PhRfidChipReaderBase *>(&reader) != nullptr;
  });
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhRfidChipPlugin>("RfidChipPlugin")
      .module("RfidChip")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRfidChipPlugin::initialize)
      .method("finalize", &PhRfidChipPlugin::finalize);
}
