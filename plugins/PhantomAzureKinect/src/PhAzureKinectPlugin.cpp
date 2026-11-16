#include "PhAzureKinectPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhAzureKinectDeviceResource.hpp"

bool PhAzureKinectPlugin::initialize() {
  if (_initialized)
    return false;
  // Nothing to register by hand: the device resource is a reflected type, so
  // the asset browser offers it and the engine's sensor consumers take it as
  // soon as this module is loaded. The SDK starts when a camera is wanted.
  _initialized = true;
  return true;
}

void PhAzureKinectPlugin::finalize() {
  if (!_initialized)
    return;
  // The SDK's log callback is this module's code, unmapped right after this
  // returns. The cameras the engine has stopped already.
  PhAzureKinectDeviceResource::shutdown();
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhAzureKinectPlugin>("AzureKinectPlugin")
      .module("AzureKinect")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhAzureKinectPlugin::initialize)
      .method("finalize", &PhAzureKinectPlugin::finalize);
}
