#include "PhMariaDbPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhMariaDbProvider.hpp"

#include <mysql.h>

bool PhMariaDbPlugin::initialize() {
  // Before any thread makes a connection: mysql_init would do it on the
  // first, racing the others.
  if (mysql_library_init(0, nullptr, nullptr) != 0)
    return false;
  // The provider server takes it out again with this plugin, closing the
  // connections it made, before finalize().
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhMariaDbProvider>());
  return true;
}

void PhMariaDbPlugin::finalize() { mysql_library_end(); }
