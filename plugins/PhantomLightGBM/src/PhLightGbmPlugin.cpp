#include "PhLightGbmPlugin.hpp"
#include "PhLightGbmBackend.hpp"
#include <PhEngine.hpp>
#include <PhMlServer.hpp>
#include <PhReflection.hpp>

struct PhLightGbmPlugin::Impl {
  bool initialized = false;
};

PhLightGbmPlugin::PhLightGbmPlugin() : _impl(std::make_unique<Impl>()) {}

PhLightGbmPlugin::~PhLightGbmPlugin() = default;

bool PhLightGbmPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhMlServer>())
    server->registerBackend(std::make_shared<PhLightGbmBackend>());
  _impl->initialized = true;
  return true;
}

void PhLightGbmPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhMlServer>())
    server->unregisterBackend("lightgbm");
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhLightGbmPlugin>("PhLightGbmPlugin").module("LightGBM")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhLightGbmPlugin::initialize)
      .method("finalize", &PhLightGbmPlugin::finalize);
}
