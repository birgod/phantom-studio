#include "PhSqlitePlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhSqliteProvider.hpp"

bool PhSqlitePlugin::initialize() {
  // The provider server takes it out again with this plugin, closing the
  // connections it made first.
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhSqliteProvider>());
  return true;
}

void PhSqlitePlugin::finalize() {}

PH_REGISTRATION {
  PhType<PhSqlitePlugin>("SqlitePlugin")
      .module("SQLite")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhSqlitePlugin::initialize)
      .method("finalize", &PhSqlitePlugin::finalize);
}
