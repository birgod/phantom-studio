#pragma once

#include "math/PhQuaternion.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <optional>
#include <string>

// A pan-tilt-zoom camera: a head that turns and a lens that zooms, both told
// where to go over a control protocol (VISCA, Panasonic's), and asked where
// they are. What every such head has in common; a plugin speaks the protocol.
//
// Angles are degrees: pan positive to the right (clockwise seen from above),
// tilt positive upwards -- FreeD's sense. Rings are 0 to 1: zoom 0 wide, focus
// 0 near, iris 0 closed, which is how a Lens asset counts them.

// Where the head says it is. Unset: it does not say, or has not yet.
struct PhPtzReading {
  std::optional<double> pan;
  std::optional<double> tilt;
  std::optional<float> zoom;
  std::optional<float> focus;
  std::optional<float> iris;
  std::optional<bool> autoFocus;
};

// What to tell it: each field set when it changed since the last.
struct PhPtzCommand {
  // Go to, at the head's fastest.
  std::optional<double> pan;
  std::optional<double> tilt;
  // Turn at, degrees a second; 0 stops. Pan and tilt together.
  std::optional<double> panSpeed;
  std::optional<double> tiltSpeed;
  std::optional<float> zoom;
  std::optional<float> focus;
  std::optional<float> iris;
  std::optional<bool> autoFocus;

  bool empty() const {
    return !pan && !tilt && !panSpeed && !tiltSpeed && !zoom && !focus &&
           !iris && !autoFocus;
  }
};

// One open link to a head. Made, used and destroyed on the resource's driver
// thread.
class PH_API PhPtzCamera {
public:
  virtual ~PhPtzCamera() = default;

  // Who it talks to, for the log and the status.
  virtual const std::string &source() const = 0;

  // Send what changed. False with the reason when the link has failed.
  virtual bool apply(const PhPtzCommand &command, std::string &error) = 0;

  // Ask where it is: one round of questions. False with the reason when the
  // head does not answer.
  virtual bool read(PhPtzReading &reading, std::string &error) = 0;

  // The least time between rounds: a protocol that must not be asked faster
  // says so (Panasonic's wants 130 ms between messages).
  virtual std::chrono::milliseconds interval() const {
    return std::chrono::milliseconds(10);
  }
};

// Pan and tilt as a rotation in a scene's axes, as FreeD's are: a head at no
// pan and no tilt looks down +z.
PH_API PhQuaternionf phPtzRotation(double pan, double tilt);

// A speed in degrees a second as one of a protocol's speed steps: the step in
// `table` (degrees a second, ascending, the first being step `first`) nearest
// it. 0 for a speed of 0.
PH_API int phPtzSpeedStep(double degreesPerSecond, const double *table,
                          int count, int first = 1);
