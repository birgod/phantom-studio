#include "PhTorchPlugin.hpp"

#include <PhEngine.hpp>
#include <ml/PhMlServer.hpp>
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
  if (auto *server = PhEngine::getInstance().findSubsystem<PhMlServer>())
    server->registerBackend(std::make_shared<PhTorchBackend>());
  _impl->initialized = true;
  return true;
}

void PhTorchPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhMlServer>())
    server->unregisterBackend("torch");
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
