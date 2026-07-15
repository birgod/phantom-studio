#include "PhMujocoPlugin.hpp"
#include "PhMujocoImporter.hpp"
#include "PhMujocoProvider.hpp"
#include <PhAssetInstancer.hpp>
#include <PhEngine.hpp>
#include <PhPhysicsServer.hpp>
#include <PhReflection.hpp>

struct PhMujocoPlugin::Impl {
  bool initialized = false;
};

PhMujocoPlugin::PhMujocoPlugin() : _impl(std::make_unique<Impl>()) {}

PhMujocoPlugin::~PhMujocoPlugin() = default;

bool PhMujocoPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhPhysicsServer>())
    server->registerProvider(std::make_shared<PhMujocoProvider>());
  if (auto *instancer =
          PhEngine::getInstance().getSubsystem<PhAssetInstancer>()) {
    auto importer = [](const PhDropPayload &payload, PhAssetInstancer &) {
      return importMujocoScene(payload.path);
    };
    instancer->registerFileImporter3d("xml", importer);
    instancer->registerFileImporter3d("mjcf", importer);
  }
  _impl->initialized = true;
  return true;
}

void PhMujocoPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhPhysicsServer>())
    server->unregisterProvider("mujoco");
  if (auto *instancer =
          PhEngine::getInstance().getSubsystem<PhAssetInstancer>()) {
    instancer->unregisterFileImporter3d("xml");
    instancer->unregisterFileImporter3d("mjcf");
  }
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhMujocoPlugin>("PhMujocoPlugin")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhMujocoPlugin::initialize)
      .method("finalize", &PhMujocoPlugin::finalize);
}
