#include "PhAzureKinectPlugin.hpp"
#include "PhAzureKinectDeviceResource.hpp"
#include <PhReflection.hpp>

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
  // The drivers' threads, and the SDK's log callback, run this module's code,
  // and it is unmapped right after this returns.
  PhAzureKinectDeviceResource::stopAll();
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
