#include "PhVST3Plugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhVst3Format.hpp"

bool PhVST3Plugin::initialize() {
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add<PhAudioPluginFormat>(std::make_shared<PhVst3Format>());
  return true;
}

// The server lets go of what was added, and closes the plugins of it first.
void PhVST3Plugin::finalize() {}
