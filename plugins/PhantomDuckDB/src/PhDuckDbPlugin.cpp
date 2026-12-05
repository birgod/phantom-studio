#include "PhDuckDbPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhDuckDbProvider.hpp"

bool PhDuckDbPlugin::initialize() {
  // The provider server takes it out again with this plugin, closing the
  // connections it made.
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhDuckDbProvider>());
  return true;
}

PH_REGISTRATION {
  PhType<PhDuckDbPlugin>("DuckDbPlugin")
      .module("DuckDB")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhDuckDbPlugin::initialize);
}
