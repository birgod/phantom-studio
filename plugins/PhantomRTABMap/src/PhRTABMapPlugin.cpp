#include "PhRTABMapPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhRtabmapSlam.hpp"

bool PhRTABMapPlugin::initialize() {
  // The provider server takes it out again with this plugin, and destroys
  // the sessions it handed out first.
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhRtabmapSlamProvider>());
  return true;
}

void PhRTABMapPlugin::finalize() {}
