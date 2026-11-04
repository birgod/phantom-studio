#include "PhEdsdkPlugin.hpp"
#include "PhEdsdkCameraResource.hpp"
#include "PhEdsdkHost.hpp"
#include <PhReflection.hpp>

bool PhEdsdkPlugin::initialize() {
  if (_initialized)
    return false;
  // The camera device is a reflected type. The SDK starts when a camera is asked
  // for, not when the plugin is loaded.
  _initialized = true;
  return true;
}

void PhEdsdkPlugin::finalize() {
  if (!_initialized)
    return;
  // The camera threads run this module's code, then the SDK's own thread: all of
  // it is unmapped right after.
  PhStillCameraResource::stopAll([](PhStillCameraResource &camera) {
    return dynamic_cast<PhEdsdkCameraResource *>(&camera) != nullptr;
  });
  PhEdsdkHost::instance().shutdown();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhEdsdkPlugin>("EdsdkPlugin")
      .module("EDSDK")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhEdsdkPlugin::initialize)
      .method("finalize", &PhEdsdkPlugin::finalize);
}
