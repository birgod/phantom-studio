#include "PhEdsdkPlugin.hpp"

#include "PhEdsdkCameraResource.hpp"
#include "PhEdsdkHost.hpp"

bool PhEdsdkPlugin::initialize() {
  if (_initialized)
    return false;
  // The camera device is a reflected type. The SDK starts when a camera is
  // asked for, not when the plugin is loaded.
  _initialized = true;
  return true;
}

void PhEdsdkPlugin::finalize() {
  if (!_initialized)
    return;
  // The SDK's own thread runs code unmapped right after. The cameras the
  // engine has stopped already.
  PhEdsdkHost::instance().shutdown();
  _initialized = false;
}
