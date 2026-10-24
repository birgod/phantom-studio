#include "PhRosPlugin.hpp"
#include "PhRosDeviceResource.hpp"
#include "PhRosLink.hpp"
#include "PhRosRuntime.hpp"
#include <PhReflection.hpp>

bool PhRosPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to start: the device resource is a reflected type, and ROS comes
  // up the first time one is used.
  _initialized = true;
  return true;
}

void PhRosPlugin::finalize() {
  if (!_initialized)
    return;
  // Devices and graph nodes first: their nodes and subscriptions call into
  // this module, which is unmapped right after this returns. Then ROS itself.
  PhRosDeviceResource::stopAll();
  PhRosLink::releaseAll();
  PhRosRuntime::shutdown();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhRosPlugin>("RosPlugin")
      .module("ROS")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRosPlugin::initialize)
      .method("finalize", &PhRosPlugin::finalize);
}
