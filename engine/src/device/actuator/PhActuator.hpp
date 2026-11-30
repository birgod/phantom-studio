#pragma once

#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

// What a device moves or switches when told: a servo's angle, a motor's speed,
// a gripper's force, a lamp's brightness, a relay. The third shape a device
// offers, next to what it measures (PhSensor) and what it does on request
// (PhDeviceService): an actuator is *commanded* -- the newest command is the
// one that counts, and it holds until the next.
//
// The engine owns the kinds and the units, nothing device-specific: a plugin
// (or a simulator -- MuJoCo's position / velocity / motor actuators are the
// first three kinds) creates one per moving part, applies what it is commanded
// to, and reports what it measured back when it can. A graph, a script or an
// ML policy commands it without learning what the hardware is.
//
// Units are fixed here, as for sensors, so a command means the same thing on
// every device: metres or radians, per second for velocities, newtons or
// newton-metres for effort.
enum class PhActuatorType : uint8_t {
  Position, // a target position: rad (rotary) or m (linear) -- a servo
  Velocity, // a target speed: rad/s or m/s -- a wheel, a conveyor
  Effort,   // a target torque or force: N*m or N -- a motor driven open loop
  Level,    // a fraction 0..1 -- a dimmer, a fan, a valve opening
  Switch,   // on or off, 1 or 0 -- a relay, an LED, a solenoid
};

// How a Position, Velocity or Effort actuator moves, which is what its units
// are (radians or metres) and how it is drawn. About, or along, the
// actuator's own +z: a servo's shaft points down its z, and its angle is
// measured from its +x towards its +y, right handed -- the device frame being
// the optical one (x right, y down, z forward), as for sensors.
enum class PhActuatorMotion : uint8_t {
  Rotary,
  Linear,
};

// The span a command is clamped to. An empty range (max <= min) clamps
// nothing; Level and Switch have theirs fixed by their kind.
struct PhActuatorRange {
  float min = 0.0f;
  float max = 0.0f;

  bool isLimited() const { return max > min; }
  bool operator==(const PhActuatorRange &) const = default;
};

// One commanded part of a device. Safe from any thread.
class PH_API PhActuator {
public:
  // What the driver does with a command, called on the commanding thread
  // right after the target is stored. Keep it short (hand it to the driver's
  // own thread if applying it can block for long).
  using Handler = std::function<void(float target)>;

  PhActuator(PhActuatorType type, std::string name, PhActuatorRange range = {});
  ~PhActuator();

  PhActuator(const PhActuator &) = delete;
  PhActuator &operator=(const PhActuator &) = delete;

  PhActuatorType type() const { return _type; }
  // The plugin's name for it, unique within its device ("Servo", "Left
  // wheel"). What a scene stores to say which actuator it means.
  const std::string &name() const { return _name; }

  // Where commands are clamped. May change with the device's settings.
  PhActuatorRange range() const;
  void setRange(PhActuatorRange range);

  // Rotary unless the plugin says otherwise.
  PhActuatorMotion motion() const;
  void setMotion(PhActuatorMotion motion);

  // Where it sits on its device: its own frame in the device's, as a sensor's
  // pose is (PhSensor::toDevice). What places it in the 3D view, and what a
  // simulator matches to a joint.
  PhMatrix4f toDevice() const;
  void setToDevice(const PhMatrix4f &pose);

  // ── Consumer side ──────────────────────────────────────────────────────
  // Command a target. Clamped to the range (and to 0..1 for Level, to 0 or 1
  // for Switch); returns what was stored. A NaN is refused and returns the
  // current target: a policy that diverged must not throw an arm across the
  // room.
  float command(float value);

  // Stop driving it: a servo goes limp, a motor coasts. The target is
  // forgotten and the next command takes over again. A driver that can let go
  // reads released() each time it applies commands (no handler call: there is
  // no target to hand over); one that cannot keeps its last.
  void release();
  bool released() const;

  // The last command, after clamping. False before the first, and after a
  // release.
  bool hasTarget() const;
  float target() const;
  // Rises once per command.
  uint64_t commandCount() const;
  // Whether a command of `value` goes on moving something after the commander
  // has gone: a wheel at speed. Whoever holds such a value commands it again
  // and again, even unchanged, so that a driver can take a command that stopped
  // coming for a commander that stopped (PhFeetechBusResource::commandTimeout).
  bool needsRenewing(float value) const {
    return _type == PhActuatorType::Velocity && value != 0.0f;
  }

  // What the device measured, when it can measure it (a smart servo's
  // position, an encoder's speed). False when it cannot or has not yet.
  bool hasFeedback() const;
  float feedback() const;

  // Where it is, for an actuator whose feedback is something else: a wheel's
  // angle, in radians (or metres), counted on past a turn from wherever the
  // device started. What its feedback is for a Position actuator. Integrating
  // a measured speed drifts; this does not. False when the device cannot tell.
  bool hasPosition() const;
  float position() const;

  // ── Driver side ────────────────────────────────────────────────────────
  void setHandler(Handler handler);
  void setFeedback(float value);
  void setPosition(float value);
  // Forget the target and the feedback: the device stopped, and what it was
  // told before is not what it is doing now.
  void reset();

private:
  float clamp(float value) const;

  const PhActuatorType _type;
  const std::string _name;

  std::mutex _applyMutex; // serialises command() with its handler call
  mutable std::mutex _mutex;
  PhActuatorRange _range;
  PhActuatorMotion _motion = PhActuatorMotion::Rotary;
  PhMatrix4f _toDevice = PhMatrix4f::Identity();
  Handler _handler;
  bool _hasTarget = false;
  bool _released = false;
  float _target = 0.0f;
  uint64_t _commandCount = 0;
  bool _hasFeedback = false;
  float _feedback = 0.0f;
  bool _hasPosition = false;
  float _position = 0.0f;
};

PH_API const char *phActuatorTypeName(PhActuatorType type);
