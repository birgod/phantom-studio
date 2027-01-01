#pragma once

#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhPhysicsSettingsResource.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhRigidBodyComponent3d;

class PH_API PhJointComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhJointComponent3d();
  ~PhJointComponent3d() override;

  PhJointComponent3d(const PhJointComponent3d &) = delete;
  PhJointComponent3d &operator=(const PhJointComponent3d &) = delete;

  PhPhysicsJointType jointType() const;
  void setJointType(PhPhysicsJointType type);

  PhRef<PhRigidBodyComponent3d> connectedBody() const;
  void setConnectedBody(PhRef<PhRigidBodyComponent3d> body);

  PhVector3f anchor() const;
  void setAnchor(const PhVector3f &anchor);

  PhVector3f axis() const;
  void setAxis(const PhVector3f &axis);

  float lowerLimit() const;
  void setLowerLimit(float limit);

  float upperLimit() const;
  void setUpperLimit(float limit);

  // Of a Ball, in radians: how far its axis swings to all sides from where the
  // two stood when the scene started, and how far it turns about it either way.
  // 0 for any.
  float swingLimit() const;
  void setSwingLimit(float limit);
  float twistLimit() const;
  void setTwistLimit(float limit);

  bool isMotorEnabled() const;
  void setMotorEnabled(bool enabled);

  float motorTarget() const;
  void setMotorTarget(float target);

  float motorStrength() const;
  void setMotorStrength(float strength);

  // Dynamics of the degree of freedom. Damping is the one that matters most:
  // an undamped articulated model oscillates rather than settling.
  float damping() const;
  void setDamping(float damping);
  float stiffness() const;
  void setStiffness(float stiffness);
  float springReference() const;
  void setSpringReference(float reference);
  // The displacement past which the spring's reference moves with the joint
  // and the bend stays. Zero keeps the spring elastic.
  float springYield() const;
  void setSpringYield(float yield);
  float armature() const;
  void setArmature(float armature);
  float frictionLoss() const;
  void setFrictionLoss(float friction);

  // Backend-specific tuning of how the limits are enforced. Ignored by a
  // backend it was not written for.
  PhRef<PhPhysicsSettingsResource> settings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);

  // Coordinate the joint starts at (the model's home pose).
  float initialPosition() const;
  void setInitialPosition(float position);

  // How much it can take before it breaks, in N and N m; 0 for any.
  float breakForce() const;
  void setBreakForce(float force);
  float breakTorque() const;
  void setBreakTorque(float torque);

  // Until it is mended, or the scene stops. Another joint between the same two
  // goes with it: between them they are one.
  bool isBroken() const;
  void breakNow();
  // Holds the two as they stand by then.
  void mend();

  // For the scene: what it had to take in a step of physics.
  void bear(float force, float torque);

protected:
  void onStop() override;

private:
  void setBroken(bool isBroken);
};
