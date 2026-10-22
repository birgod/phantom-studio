#include "PhRealsensePlugin.hpp"
#include "PhRealsenseProvider.hpp"
#include <PhEngine.hpp>
#include <PhReflection.hpp>
#include <PhSensorServer.hpp>

bool PhRealsensePlugin::initialize() {
  if (_initialized)
    return false;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhSensorServer>())
    server->registerProvider(std::make_shared<PhRealsenseProvider>());
  _initialized = true;
  return true;
}

void PhRealsensePlugin::finalize() {
  if (!_initialized)
    return;
  // Stops every camera this backend opened and joins their threads before the
  // module is unmapped.
  if (auto *server = PhEngine::getInstance().getSubsystem<PhSensorServer>())
    server->unregisterProvider(PhRealsenseProvider::kName);
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhRealsensePlugin>("RealsensePlugin")
      .module("Realsense")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRealsensePlugin::initialize)
      .method("finalize", &PhRealsensePlugin::finalize);
}
