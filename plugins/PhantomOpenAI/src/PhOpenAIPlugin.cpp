#include "PhOpenAIPlugin.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiServer.hpp>
#include <core/PhProviderServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhOpenAIProvider.hpp"

struct PhOpenAIPlugin::Impl {
  bool initialized = false;
};

PhOpenAIPlugin::PhOpenAIPlugin() : _impl(std::make_unique<Impl>()) {}

PhOpenAIPlugin::~PhOpenAIPlugin() = default;

bool PhOpenAIPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>()) {
    providers->add(std::make_shared<PhOpenAIProvider>());
    providers->add(std::make_shared<PhCodexProvider>());
  }
  _impl->initialized = true;
  return true;
}

void PhOpenAIPlugin::finalize() {
  if (!_impl->initialized)
    return;
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhOpenAIPlugin>("OpenAIPlugin")
      .module("OpenAI")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhOpenAIPlugin::initialize)
      .method("finalize", &PhOpenAIPlugin::finalize);
}
