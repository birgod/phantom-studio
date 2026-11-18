#include "PhMujocoPlugin.hpp"

#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhProviderServer.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/PhResourceServer.hpp>
#include <scene/3d/PhFileImporter3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/PhDropServer.hpp>
#include "PhMujocoImporter.hpp"
#include "PhMujocoProvider.hpp"

#include <memory>

namespace {

// An MJCF dropped into a 3D scene. Resolved as an asset first: opening it
// publishes the visual sub-resources under stable ids, which the subtree then
// references. A path that is no asset is imported as a plain file.
class PhMujocoFileImporter : public PhFileImporter3dInterface {
public:
  const char *name() const override { return "mujoco"; }
  const std::vector<std::string> &extensions() const override {
    static const std::vector<std::string> extensions{"xml", "mjcf"};
    return extensions;
  }
  std::unique_ptr<PhNode3d> import(const PhDropPayload &payload,
                                   PhDropServer &drops) override {
    return importMujocoDrop(payload, drops);
  }
};

} // namespace

struct PhMujocoPlugin::Impl {
  bool initialized = false;
};

PhMujocoPlugin::PhMujocoPlugin() : _impl(std::make_unique<Impl>()) {}

PhMujocoPlugin::~PhMujocoPlugin() = default;

bool PhMujocoPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhMujocoProvider>());
  _impl->initialized = true;
  return true;
}

void PhMujocoPlugin::finalize() {
  if (!_impl->initialized)
    return;
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhMujocoFileImporter>("MujocoFileImporter")
      .module("Mujoco")
      .constructor<>()
      .base_class<PhFileImporter3dInterface>()
      .type_meta(PhMeta::Description,
                 "Makes a dropped MuJoCo model (.xml, .mjcf) a scene subtree");

  PhType<PhMujocoPlugin>("MujocoPlugin")
      .module("Mujoco")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhMujocoPlugin::initialize)
      .method("finalize", &PhMujocoPlugin::finalize);
}
