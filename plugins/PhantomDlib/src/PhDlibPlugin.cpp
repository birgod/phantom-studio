#include "PhDlibPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhDlibFaces.hpp"

bool PhDlibPlugin::initialize() {
  if (_initialized)
    return false;
  _initialized = true;
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(phCreateDlibFaceProvider());
  return true;
}

void PhDlibPlugin::finalize() {
  if (!_initialized)
    return;
  // The steps the server holds are this module's code: they go with the
  // provider, before the module does.
  _initialized = false;
}
