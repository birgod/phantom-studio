#include "PhOpenMVGPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhOpenMvgSfm.hpp"

bool PhOpenMVGPlugin::initialize() {
  // The provider server takes it out again with this plugin, after the
  // reconstruction under way (told to stop) has returned.
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhOpenMvgSfmProvider>());
  return true;
}

void PhOpenMVGPlugin::finalize() {}
