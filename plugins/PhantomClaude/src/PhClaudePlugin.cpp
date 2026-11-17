#include "PhClaudePlugin.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiServer.hpp>
#include <core/PhProviderServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhClaudeProvider.hpp"

struct PhClaudePlugin::Impl {
  bool initialized = false;
};

PhClaudePlugin::PhClaudePlugin() : _impl(std::make_unique<Impl>()) {}

PhClaudePlugin::~PhClaudePlugin() = default;

bool PhClaudePlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>()) {
    providers->add(std::make_shared<PhClaudeProvider>());
    providers->add(std::make_shared<PhClaudeCodeProvider>());
  }
  _impl->initialized = true;
  return true;
}

void PhClaudePlugin::finalize() {
  if (!_impl->initialized)
    return;
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhClaudePlugin>("ClaudePlugin")
      .module("Claude")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhClaudePlugin::initialize)
      .method("finalize", &PhClaudePlugin::finalize);
}
