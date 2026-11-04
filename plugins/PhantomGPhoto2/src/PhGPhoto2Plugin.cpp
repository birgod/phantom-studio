#include "PhGPhoto2Plugin.hpp"
#include "PhGPhoto2CameraResource.hpp"
#include "PhGPhoto2Library.hpp"
#include <PhLog.hpp>
#include <PhReflection.hpp>

bool PhGPhoto2Plugin::initialize() {
  if (_initialized)
    return false;
  // ⚠️ Without this libgphoto2 looks where it was built, and quietly finds no
  // cameras: nothing fails, the list is just empty.
  if (!phGPhoto2UseBundledLibraries())
    PH_LOG_WARN("gphoto2: cannot locate this plugin's bundle; no camera will "
                "be found");
  _initialized = true;
  return true;
}

void PhGPhoto2Plugin::finalize() {
  if (!_initialized)
    return;
  // The camera threads run this module's code and hold libgphoto2's drivers.
  PhStillCameraResource::stopAll([](PhStillCameraResource &camera) {
    return dynamic_cast<PhGPhoto2CameraResource *>(&camera) != nullptr;
  });
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhGPhoto2Plugin>("GPhoto2Plugin")
      .module("GPhoto2")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhGPhoto2Plugin::initialize)
      .method("finalize", &PhGPhoto2Plugin::finalize);
}
