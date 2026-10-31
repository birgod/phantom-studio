#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

// A base on omni wheels -- three at 120 degrees, as LeKiwi has, or any number
// -- driven by how the base is to move rather than wheel by wheel: forward,
// to the left, and turning counterclockwise seen from above (ROS's x, y and
// yaw). Out comes each wheel's speed, a tensor in the order `wheelAngles`
// lists them, for an Actuator Array node to command
// ("base_left_wheel, base_back_wheel, base_right_wheel").
//
// Each wheel, turning positively, pushes the base along its angle (degrees
// from forward, counterclockwise) and turns it counterclockwise:
//
//   wheel speed = (cos a * forward + sin a * left + baseRadius * turn)
//                 / wheelRadius
//
// LeKiwi's, as LeRobot drives it, are the defaults: wheels of 5 cm, 12.5 cm
// from the middle, at 150, -90 and 30 degrees (left, back, right). A wheel
// told past `maxWheelSpeed` slows them all alike, so the base keeps its
// heading and only goes slower.
//
// LeRobot speaks the servos' own direction, in which a positive wheel's axis
// points into the base. LeKiwi's URDF has them pointing out, so wheels named
// for its joints (their servos `reverse`d) want `reverseWheels`.
//
// `normalized` speaks [-1, 1], a stick's: 1 is `maxSpeed` forward or to the
// left and `maxTurn` turning. Going back, "wheelFeedback" (an Actuator Array's
// "feedback") gives how the base is actually moving, in the same units.
class PH_API PhOmniBaseNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOmniBaseNode();
  ~PhOmniBaseNode() override;

  float wheelRadius() const;
  void setWheelRadius(float metres);
  float baseRadius() const;
  void setBaseRadius(float metres);
  // Degrees, comma or space separated, one per wheel.
  const std::string &wheelAngles() const;
  void setWheelAngles(const std::string &degrees);
  // rad/s.
  float maxWheelSpeed() const;
  void setMaxWheelSpeed(float radiansPerSecond);
  bool reverseWheels() const;
  void setReverseWheels(bool reverse);

  bool normalized() const;
  void setNormalized(bool normalized);
  // What 1 means when normalized: m/s, and rad/s.
  float maxSpeed() const;
  void setMaxSpeed(float metresPerSecond);
  float maxTurn() const;
  void setMaxTurn(float radiansPerSecond);

  void process() override;
};
