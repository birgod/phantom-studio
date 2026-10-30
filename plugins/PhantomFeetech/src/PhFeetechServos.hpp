#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

// One servo on the bus, as a line of a FeetechBusResource's servo list:
//
//   <id> <name> [velocity] [reverse] [zero=<steps>] [min=<rad>] [max=<rad>]
//
//   1 arm_shoulder_pan
//   2 arm_shoulder_lift reverse zero=1980 min=-1.6 max=1.6
//   7 base_left_wheel velocity
//
// `name` is the actuator's, so a robot whose joint is called that drives it
// (PhRobotComponent3d). A position servo's angle is 0 at `zero` (2048, the
// middle of its turn, unless calibrated), positive the way its shaft turns
// with rising steps -- or the other way with `reverse`, for a joint whose axis
// points the other way. `velocity` makes it a wheel: turning at a speed,
// endlessly. `min` / `max` limit a position servo's commands, in radians.
// Anything after '#' is a comment.
struct PhFeetechServo {
  uint8_t id = 1;
  std::string name;
  bool velocity = false;
  bool reversed = false;
  int zero = 2048;
  std::optional<float> min;
  std::optional<float> max;

  // Steps and radians, this servo's way round.
  float angleOf(int steps) const;
  int stepsFor(float angle) const; // clamped to the turn, 0..4095
  float speedOf(int stepsPerSecond) const;
  int stepsPerSecondFor(float speed) const; // clamped to kMaxSpeed
  // How far `steps` turns it, past a turn: a wheel counted on.
  float turnOf(long long steps) const;

  // The angles its commands are clamped to: what min / max say, within what
  // the turn reaches from zero.
  float lowest() const;
  float highest() const;
};

// The fastest a velocity servo is told to turn, in steps per second: about
// what an STS3215 reaches at 12 V (0.222 s / 60 degrees).
inline constexpr int kPhFeetechMaxSpeed = 3000;

// Parse a servo list. Lines that cannot be read are skipped, each described
// in `errors`; an id or name used twice keeps the first.
std::vector<PhFeetechServo> phFeetechParseServos(const std::string &text,
                                                 std::vector<std::string> *errors =
                                                     nullptr);

// The same list with each listed id's zero set to the given steps, comments
// and everything else as they were.
std::string phFeetechSetZeros(const std::string &text,
                              const std::map<uint8_t, int> &zeros);
