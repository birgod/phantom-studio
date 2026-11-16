#include "PhPcapPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhPcapDeviceList.hpp"
#include "PhPcapPlayer.hpp"
#include "PhPcapRecorder.hpp"

bool PhPcapPlugin::initialize() {
  if (_initialized)
    return false;
  // The nodes are reflected types: the graph offers them as soon as this module
  // is loaded.
  _initialized = true;
  return true;
}

void PhPcapPlugin::finalize() {
  if (!_initialized)
    return;
  // Their threads run this module's code, which is unmapped next.
  PhPcapPlayer::stopAll();
  PhPcapRecorder::stopAll();
  PhPcapDeviceList::stopAll();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhPcapPlugin>("PcapPlugin")
      .module("Pcap")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhPcapPlugin::initialize)
      .method("finalize", &PhPcapPlugin::finalize);
}
