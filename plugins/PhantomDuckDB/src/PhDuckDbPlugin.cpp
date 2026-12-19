#include "PhDuckDbPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhDuckDbProvider.hpp"

bool PhDuckDbPlugin::initialize() {
  // The provider server takes it out again with this plugin, closing the
  // connections it made.
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhDuckDbProvider>());
  return true;
}
