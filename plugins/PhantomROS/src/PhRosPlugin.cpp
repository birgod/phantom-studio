#include "PhRosPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/3d/PhFileImporter3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/PhDropServer.hpp>
#include "PhRosDeviceResource.hpp"
#include "PhRosLink.hpp"
#include "PhRosPublisherResource.hpp"
#include "PhRosRuntime.hpp"
#include "PhUrdfImporter.hpp"

namespace {

// A URDF dropped into a 3D scene.
class PhUrdfFileImporter : public PhFileImporter3dInterface {
public:
  const char *name() const override { return "urdf"; }
  const std::vector<std::string> &extensions() const override {
    static const std::vector<std::string> extensions{"urdf"};
    return extensions;
  }
  std::unique_ptr<PhNode3d> import(const PhDropPayload &payload,
                                   PhDropServer &drops) override {
    return importUrdfDrop(payload, drops);
  }
};

} // namespace

bool PhRosPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to start: the device resource and the URDF importer are reflected
  // types, and ROS comes up the first time a device is used. A URDF needs no
  // ROS at all, its meshes are read through whichever codecs are loaded.
  _initialized = true;
  return true;
}

void PhRosPlugin::finalize() {
  if (!_initialized)
    return;
  // Publishers and graph nodes first (the plugin server has already stopped
  // the devices): their threads and subscriptions call into this module, which
  // is unmapped right after this returns. Then ROS itself.
  PhRosPublisherResource::stopAll();
  PhRosLink::releaseAll();
  PhRosRuntime::shutdown();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhUrdfFileImporter>("UrdfFileImporter")
      .module("ROS")
      .constructor<>()
      .base_class<PhFileImporter3dInterface>()
      .type_meta(PhMeta::Description,
                 "Makes a dropped URDF robot a scene subtree");

  PhType<PhRosPlugin>("RosPlugin")
      .module("ROS")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRosPlugin::initialize)
      .method("finalize", &PhRosPlugin::finalize);
}
