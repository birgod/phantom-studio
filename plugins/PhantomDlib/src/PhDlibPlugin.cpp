#include "PhDlibPlugin.hpp"

#include <PhEngine.hpp>
#include <cv/PhFaceServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhDlibFaces.hpp"

bool PhDlibPlugin::initialize() {
  if (_initialized)
    return false;
  _initialized = true;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhFaceServer>())
    server->registerProvider(phCreateDlibFaceProvider());
  return true;
}

void PhDlibPlugin::finalize() {
  if (!_initialized)
    return;
  // The steps the server holds are this module's code: they go with the
  // provider, before the module does.
  if (auto *server = PhEngine::getInstance().findSubsystem<PhFaceServer>())
    server->unregisterProvider(kPhDlibProvider);
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhDlibPlugin>("DlibPlugin")
      .module("Dlib")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhDlibPlugin::initialize)
      .method("finalize", &PhDlibPlugin::finalize);
}
