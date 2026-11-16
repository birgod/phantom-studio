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

  PhPhysicsJointType getJointType() const;
  void setJointType(PhPhysicsJointType type);

  PhRef<PhRigidBodyComponent3d> getConnectedBody() const;
  void setConnectedBody(PhRef<PhRigidBodyComponent3d> body);

  PhVector3f getAnchor() const;
  void setAnchor(const PhVector3f &anchor);

  PhVector3f getAxis() const;
  void setAxis(const PhVector3f &axis);

  float getLowerLimit() const;
  void setLowerLimit(float limit);

  float getUpperLimit() const;
  void setUpperLimit(float limit);

  bool isMotorEnabled() const;
  void setMotorEnabled(bool enabled);

  float getMotorTarget() const;
  void setMotorTarget(float target);

  float getMotorStrength() const;
  void setMotorStrength(float strength);

  // Dynamics of the degree of freedom. Damping is the one that matters most:
  // an undamped articulated model oscillates rather than settling.
  float getDamping() const;
  void setDamping(float damping);
  float getStiffness() const;
  void setStiffness(float stiffness);
  float getSpringReference() const;
  void setSpringReference(float reference);
  // The displacement past which the spring's reference moves with the joint
  // and the bend stays. Zero keeps the spring elastic.
  float getSpringYield() const;
  void setSpringYield(float yield);
  float getArmature() const;
  void setArmature(float armature);
  float getFrictionLoss() const;
  void setFrictionLoss(float friction);

  // Backend-specific tuning of how the limits are enforced. Ignored by a
  // backend it was not written for.
  PhRef<PhPhysicsSettingsResource> getSettings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);

  // Coordinate the joint starts at (the model's home pose).
  float getInitialPosition() const;
  void setInitialPosition(float position);
};
