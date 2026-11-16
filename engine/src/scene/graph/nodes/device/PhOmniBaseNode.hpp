#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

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
//
// moveBy() makes one short move on its own, at `moveSpeed` and `moveTurnSpeed`,
// and then stops: for what decides in steps, as a language model does. It goes
// by time, not by what the wheels report, so how far is only as good as their
// grip. A move past `maxMoveDistance` or `maxMoveTurn` is refused, and any
// input that is not at rest ends the move and takes over: a hand on the stick
// outranks it, and for `moveHoldoff` seconds after the last touch a new move is
// refused. A move also ends with the graph, and with a stall: it never picks up
// again later, when nobody expects the base to set off.
//
// From a graph, `move` does the same with "moveForward", "moveLeft" and
// "moveTurn", and `stopMove` stops. However a move ends, or is refused,
// `moveEnded` fires with "moveResult" saying how: what a Tool Result hands back
// to an Agent. `interrupted` fires as well when a hand ended it: wire it to the
// Agent's `stop`, so the next thing it decides is not to carry on.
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

  // Metres forward and to the left and radians counterclockwise, all done
  // together, replacing a move under way. False when refused: past the limits,
  // or not numbers. Safe from any thread.
  bool moveBy(float forward, float left, float turn);
  void stopMove();
  bool moving() const;
  // m/s and rad/s; never past maxSpeed and maxTurn.
  float moveSpeed() const;
  void setMoveSpeed(float metresPerSecond);
  float moveTurnSpeed() const;
  void setMoveTurnSpeed(float radiansPerSecond);
  // The longest one move may be: metres, and radians.
  float maxMoveDistance() const;
  void setMaxMoveDistance(float metres);
  float maxMoveTurn() const;
  void setMaxMoveTurn(float radians);
  // Seconds after the last touch of the inputs that a move is refused.
  float moveHoldoff() const;
  void setMoveHoldoff(float seconds);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
