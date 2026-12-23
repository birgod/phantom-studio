#include "PhCLAPPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhClapFormat.hpp"

bool PhCLAPPlugin::initialize() {
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add<PhAudioPluginFormat>(std::make_shared<PhClapFormat>());
  return true;
}

// The server lets go of what was added, and closes the plugins of it first.
void PhCLAPPlugin::finalize() {}
