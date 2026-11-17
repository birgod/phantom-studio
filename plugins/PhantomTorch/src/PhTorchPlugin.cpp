#include "PhTorchPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhTorchBackend.hpp"

struct PhTorchPlugin::Impl {
  bool initialized = false;
};

PhTorchPlugin::PhTorchPlugin() : _impl(std::make_unique<Impl>()) {}

PhTorchPlugin::~PhTorchPlugin() = default;

bool PhTorchPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhTorchBackend>());
  _impl->initialized = true;
  return true;
}

void PhTorchPlugin::finalize() {
  if (!_impl->initialized)
    return;
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhTorchPlugin>("TorchPlugin")
      .module("Torch")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhTorchPlugin::initialize)
      .method("finalize", &PhTorchPlugin::finalize);
}
