#include "PhOpen3DPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhOpen3DProviders.hpp"

bool PhOpen3DPlugin::initialize() {
  // The provider server takes them out again with this plugin, after the
  // calls under way (told to stop) have returned.
  if (auto *providers =
          PhEngine::instance().findSubsystem<PhProviderServer>()) {
    providers->add(std::make_shared<PhOpen3DSurfaceProvider>());
    providers->add(std::make_shared<PhOpen3DRegistrationProvider>());
  }
  return true;
}

void PhOpen3DPlugin::finalize() {}
