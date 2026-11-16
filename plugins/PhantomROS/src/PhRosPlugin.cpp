#include "PhRosPlugin.hpp"

#include <PhEngine.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/PhDropServer.hpp>
#include "PhRosDeviceResource.hpp"
#include "PhRosLink.hpp"
#include "PhRosRuntime.hpp"
#include "PhUrdfImporter.hpp"

bool PhRosPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to start: the device resource is a reflected type, and ROS comes
  // up the first time one is used. A URDF needs no ROS at all: it is read
  // here, its meshes through whichever codecs are loaded.
  if (auto *drops = PhEngine::getInstance().findSubsystem<PhDropServer>())
    drops->registerFileImporter3d("urdf", &importUrdfDrop);
  _initialized = true;
  return true;
}

void PhRosPlugin::finalize() {
  if (!_initialized)
    return;
  if (auto *drops = PhEngine::getInstance().findSubsystem<PhDropServer>())
    drops->unregisterFileImporter3d("urdf");
  // Graph nodes first (the plugin server has already stopped the devices):
  // their subscriptions call into this module, which is unmapped right after
  // this returns. Then ROS itself.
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
