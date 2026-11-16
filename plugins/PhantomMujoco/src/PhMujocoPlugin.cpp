#include "PhMujocoPlugin.hpp"

#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <physics/PhPhysicsServer.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/PhResourceServer.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/PhDropServer.hpp>
#include "PhMujocoImporter.hpp"
#include "PhMujocoProvider.hpp"

#include <memory>

struct PhMujocoPlugin::Impl {
  bool initialized = false;
};

PhMujocoPlugin::PhMujocoPlugin() : _impl(std::make_unique<Impl>()) {}

PhMujocoPlugin::~PhMujocoPlugin() = default;

bool PhMujocoPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhPhysicsServer>())
    server->registerProvider(std::make_shared<PhMujocoProvider>());
  if (auto *instancer = PhEngine::getInstance().findSubsystem<PhDropServer>()) {
    // Resolve the MJCF as an asset first: opening it publishes the visual
    // sub-resources under stable ids, which the subtree then references. Falls
    // back to a plain file import when the path is not a registered asset.
    auto importer = &importMujocoDrop;
    instancer->registerFileImporter3d("xml", importer);
    instancer->registerFileImporter3d("mjcf", importer);
  }
  _impl->initialized = true;
  return true;
}

void PhMujocoPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhPhysicsServer>())
    server->unregisterProvider("mujoco");
  if (auto *instancer = PhEngine::getInstance().findSubsystem<PhDropServer>()) {
    instancer->unregisterFileImporter3d("xml");
    instancer->unregisterFileImporter3d("mjcf");
  }
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhMujocoPlugin>("MujocoPlugin")
      .module("Mujoco")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhMujocoPlugin::initialize)
      .method("finalize", &PhMujocoPlugin::finalize);
}
