#include "PhPostgresPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhPostgresProvider.hpp"

bool PhPostgresPlugin::initialize() {
  // The provider server takes it out again with this plugin, closing the
  // connections it made first.
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhPostgresProvider>());
  return true;
}

void PhPostgresPlugin::finalize() {}

PH_REGISTRATION {
  PhType<PhPostgresPlugin>("PostgresPlugin")
      .module("PostgreSQL")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhPostgresPlugin::initialize)
      .method("finalize", &PhPostgresPlugin::finalize);
}
