#include "PhLlamaPlugin.hpp"
#include "PhLlamaProvider.hpp"
#include <PhAiServer.hpp>
#include <PhEngine.hpp>
#include <PhReflection.hpp>

struct PhLlamaPlugin::Impl {
  bool initialized = false;
};

PhLlamaPlugin::PhLlamaPlugin() : _impl(std::make_unique<Impl>()) {}

PhLlamaPlugin::~PhLlamaPlugin() = default;

bool PhLlamaPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>())
    server->registerProvider(std::make_shared<PhLlamaProvider>());
  _impl->initialized = true;
  return true;
}

void PhLlamaPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>())
    server->unregisterProvider("llama");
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
