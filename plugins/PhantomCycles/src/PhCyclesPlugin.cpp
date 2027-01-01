#include "PhCyclesPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhCyclesProvider.hpp"

bool PhCyclesPlugin::initialize() {
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhCyclesProvider>());
  return true;
}

// The server gives up a plugin's providers itself.
void PhCyclesPlugin::finalize() {}
