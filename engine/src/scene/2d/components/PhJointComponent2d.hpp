#pragma once

#include "core/PhRef.hpp"
#include "physics/PhPhysics2d.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/components/PhPhysicsComponent2d.hpp"

#include <memory>

/**
 * @brief Joins the body of its node to another body, or to the world
 *
 * The body is the one on its node or above it; the other is the one on or
 * above `connected` -- with none, the world. The joint is where `anchor` is
 * on its node, its axis (Prismatic, Wheel) at `axisAngle` from the node's x,
 * as the scene stands when it starts playing: what the bodies may do from
 * there is the joint's.
 *
 * Revolute: they turn about the anchor (limits and motor in degrees).
 * Prismatic: they slide along the axis. Wheel: slide along it on a spring and
 * turn freely (a car's wheel). Distance: the anchors keep their distance (or
 * `length`), on the connected side at `connectedAnchor`. Weld: they move as
 * one, stiff or (with a spring) soft.
 */
class PH_API PhJointComponent2d : public PhPhysicsComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhJointComponent2d();
  ~PhJointComponent2d() override;

  PhJoint2dType getType() const;
  void setType(PhJoint2dType type);
  PhRef<PhNode2d> getConnected() const;
  void setConnected(PhRef<PhNode2d> node);
  // In this node's frame.
  PhVector2f getAnchor() const;
  void setAnchor(const PhVector2f &anchor);
  // Distance: in the connected node's frame (the world's with none).
  PhVector2f getConnectedAnchor() const;
  void setConnectedAnchor(const PhVector2f &anchor);
  // Degrees from the node's x.
  float getAxisAngle() const;
  void setAxisAngle(float degrees);
  bool getCollideConnected() const;
  void setCollideConnected(bool collide);

  bool getEnableLimit() const;
  void setEnableLimit(bool enable);
  // Degrees (Revolute) or world units (Prismatic, Wheel, Distance).
  float getLower() const;
  void setLower(float lower);
  float getUpper() const;
  void setUpper(float upper);
  bool getEnableMotor() const;
  void setEnableMotor(bool enable);
  // Degrees or world units per second.
  float getMotorSpeed() const;
  void setMotorSpeed(float speed);
  // Torque (Revolute, Wheel) or force (Prismatic, Distance).
  float getMaxMotorForce() const;
  void setMaxMotorForce(float force);
  bool getEnableSpring() const;
  void setEnableSpring(bool enable);
  float getHertz() const;
  void setHertz(float hertz);
  float getDampingRatio() const;
  void setDampingRatio(float ratio);
  // Distance: the rest length; zero is the distance when it starts.
  float getLength() const;
  void setLength(float length);

  void drawGizmo(const PhGizmo2dContext &context) override;
};
