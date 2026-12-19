#include "PhPostgresPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhPostgresProvider.hpp"

bool PhPostgresPlugin::initialize() {
  // The provider server takes it out again with this plugin, closing the
  // connections it made first.
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhPostgresProvider>());
  return true;
}

void PhPostgresPlugin::finalize() {}
