#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhWebCamera;

// The one place a camera is opened, keyed by what identifies it: the device and
// the format asked of it.
//
// Two resources naming one camera must not open it twice -- two captures of
// one device, which the OS may refuse outright and which wastes a device that
// is often exclusive. Going through here makes that impossible to express.
//
// The format is part of the key because it is part of the request: two
// resources wanting the same camera at different resolutions are not asking for
// the same thing, and pretending otherwise would silently give the second one
// the first one's format.
//
// Lifetime is the shared_ptr's: the camera closes when the last holder lets go.
namespace PhWebCameraDevices {

// The capture for this device and format, opening it on the first ask. Never
// null -- a camera that will not open is still the object that reports so, the
// same as before this was shared.
PH_API std::shared_ptr<PhWebCamera> acquire(const std::string &deviceName,
                                            const std::string &formatKey);

// Drop cameras nobody holds anymore.
PH_API void collect();

// On the main thread, every engine step. Linux's SDL learns of a camera
// plugged in only through udev hotplug, and without it lists the cameras of
// start-up for good: one unplugged and plugged back in is never seen again.
// So while a capture waits for its missing camera and the system's video
// devices have changed, the camera subsystem is started again -- every
// capture closed first and opened after, which they do by themselves.
PH_API void update();

} // namespace PhWebCameraDevices
