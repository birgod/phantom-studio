#include "PhTestPlugin.hpp"
#include "PhReflection.hpp"
#include <chrono>
#include <string>

struct PhTestPlugin::Impl {
  bool initialized = false;
  std::chrono::steady_clock::time_point startTime;
  std::string pluginVersion = "1.0.0";
  int processedCount = 0;
};

PhTestPlugin::PhTestPlugin() : _impl(std::make_unique<Impl>()) {
  _impl->startTime = std::chrono::steady_clock::now();
}

PhTestPlugin::~PhTestPlugin() = default;

bool PhTestPlugin::initialize() {
  if (_impl->initialized)
    return false;

  _impl->initialized = true;
  return true;
}

void PhTestPlugin::finalize() {
  if (!_impl->initialized)
    return;

  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhTestPlugin>("PhTestPlugin")
      .constructor<>()
      .base_class<PhPluginInterface>()
      .base_class<PhObject>()
      .method("initialize", &PhTestPlugin::initialize)
      .method("finalize", &PhTestPlugin::finalize);
}
