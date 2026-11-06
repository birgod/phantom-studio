#include "PhPcapPlugin.hpp"
#include "PhPcapPlayer.hpp"
#include <PhReflection.hpp>

bool PhPcapPlugin::initialize() {
  if (_initialized)
    return false;
  // The node is a reflected type: the graph offers it as soon as this module is
  // loaded.
  _initialized = true;
  return true;
}

void PhPcapPlugin::finalize() {
  if (!_initialized)
    return;
  // Their threads run this module's code, which is unmapped next.
  PhPcapPlayer::stopAll();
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
