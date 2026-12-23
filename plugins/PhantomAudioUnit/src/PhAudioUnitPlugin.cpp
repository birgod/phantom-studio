#include "PhAudioUnitPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhAudioUnitFormat.hpp"

bool PhAudioUnitPlugin::initialize() {
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add<PhAudioPluginFormat>(std::make_shared<PhAudioUnitFormat>());
  return true;
}

// The server lets go of what was added, and closes the plugins of it first.
void PhAudioUnitPlugin::finalize() {}
