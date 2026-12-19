#include "PhSqlitePlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhSqliteProvider.hpp"

bool PhSqlitePlugin::initialize() {
  // The provider server takes it out again with this plugin, closing the
  // connections it made first.
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhSqliteProvider>());
  return true;
}

void PhSqlitePlugin::finalize() {}
