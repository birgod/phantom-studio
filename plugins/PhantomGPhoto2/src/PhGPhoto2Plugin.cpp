#include "PhGPhoto2Plugin.hpp"

#include <core/PhLog.hpp>
#include "PhGPhoto2CameraResource.hpp"
#include "PhGPhoto2Library.hpp"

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
  _initialized = false;
}
