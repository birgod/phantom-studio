#include "PhLlamaPlugin.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiServer.hpp>
#include <core/PhProviderServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhLlamaProvider.hpp"

struct PhLlamaPlugin::Impl {
  bool initialized = false;
};

PhLlamaPlugin::PhLlamaPlugin() : _impl(std::make_unique<Impl>()) {}

PhLlamaPlugin::~PhLlamaPlugin() = default;

bool PhLlamaPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhLlamaProvider>());
  _impl->initialized = true;
  return true;
}

void PhLlamaPlugin::finalize() {
  if (!_impl->initialized)
    return;
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhLlamaPlugin>("LlamaPlugin")
      .module("Llama")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhLlamaPlugin::initialize)
      .method("finalize", &PhLlamaPlugin::finalize);
}
