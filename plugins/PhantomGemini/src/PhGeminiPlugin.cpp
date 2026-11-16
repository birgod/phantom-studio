#include "PhGeminiPlugin.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhGeminiProvider.hpp"

struct PhGeminiPlugin::Impl {
  bool initialized = false;
};

PhGeminiPlugin::PhGeminiPlugin() : _impl(std::make_unique<Impl>()) {}

PhGeminiPlugin::~PhGeminiPlugin() = default;

bool PhGeminiPlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhAiServer>()) {
    server->registerProvider(std::make_shared<PhGeminiProvider>());
    server->registerProvider(std::make_shared<PhAntigravityProvider>());
  }
  _impl->initialized = true;
  return true;
}

void PhGeminiPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhAiServer>()) {
    server->unregisterProvider("gemini");
    server->unregisterProvider("antigravity");
  }
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhGeminiPlugin>("GeminiPlugin")
      .module("Gemini")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhGeminiPlugin::initialize)
      .method("finalize", &PhGeminiPlugin::finalize);
}
