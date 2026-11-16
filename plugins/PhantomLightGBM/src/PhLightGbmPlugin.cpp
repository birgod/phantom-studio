#include "PhLightGbmPlugin.hpp"

#include <PhEngine.hpp>
#include <ml/PhMlServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhLightGbmBackend.hpp"

struct PhLightGbmPlugin::Impl {
  bool initialized = false;
};

PhLightGbmPlugin::PhLightGbmPlugin() : _impl(std::make_unique<Impl>()) {}

PhLightGbmPlugin::~PhLightGbmPlugin() = default;

bool PhLightGbmPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhMlServer>())
    server->registerBackend(std::make_shared<PhLightGbmBackend>());
  _impl->initialized = true;
  return true;
}

void PhLightGbmPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhMlServer>())
    server->unregisterBackend("lightgbm");
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhLightGbmPlugin>("LightGbmPlugin")
      .module("LightGBM")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhLightGbmPlugin::initialize)
      .method("finalize", &PhLightGbmPlugin::finalize);
}
