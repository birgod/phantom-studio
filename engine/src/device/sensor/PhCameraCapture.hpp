#pragma once

#include "core/PhImage.hpp"
#include "device/sensor/PhSensors.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <stop_token>
#include <vector>

// Taking pictures from a camera that is watching something it was just made
// to show: a projector's test pattern, a screen. What is sent now reaches the
// camera some time later, so each of these waits for pictures taken after.

// What the camera sends next, after the one counted in `seen` (which it moves
// on). Null if it sends nothing for `longest` seconds, or is stopped.
PH_API std::shared_ptr<const PhCameraFrame>
phNextCameraFrame(const std::stop_token &stop, PhCameraSensor &picture,
                  uint64_t &seen, double longest = 2.0);

// How long a change of what is shown takes to come back through the camera:
// `show(false)` puts up something dark and `show(true)` something light, and
// this times how long the picture takes to stop getting brighter. Seconds, with
// some to spare; negative if the picture does not change at all, which is the
// camera looking somewhere else or what is shown not being where it looks.
PH_API float phMeasureCameraSettle(const std::stop_token &stop,
                                   PhCameraSensor &picture,
                                   const std::function<void(bool)> &show);

// `frames` pictures averaged, in `format` (R8 or RGB8), all taken after this
// was called: the one on its way now is passed over, since it may have been
// started before the change. Null if the camera stopped or was stopped.
PH_API std::shared_ptr<const PhImage>
phAverageCameraFrames(const std::stop_token &stop, PhCameraSensor &picture,
                      int frames, PhPixelFormat format);

// What each camera shows next, once every one has sent a picture since this
// was asked -- the newest of each by then. Null for one that sent none within
// `longest` seconds, and for a null sensor.
PH_API std::vector<std::shared_ptr<const PhCameraFrame>>
phNextCameraFrames(const std::stop_token &stop,
                   const std::vector<std::shared_ptr<PhCameraSensor>> &sensors,
                   double longest = 5.0);
