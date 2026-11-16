#include "PhDdsPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhDdsDomain.hpp"

bool PhDdsPlugin::initialize() {
  if (_initialized)
    return false;
  // The nodes are reflected types: the graph's menu offers them as soon as
  // this module is loaded. Participants come with the first node to use one.
  _initialized = true;
  return true;
}

void PhDdsPlugin::finalize() {
  if (!_initialized)
    return;
  // Fast DDS's threads run this module's code, which is unmapped next: every
  // participant goes, and the factory's threads with them.
  PhDdsDomain::shutdown();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhDdsPlugin>("DdsPlugin")
      .module("FastDDS")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhDdsPlugin::initialize)
      .method("finalize", &PhDdsPlugin::finalize);
}
