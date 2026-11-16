#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhPhysicsSettingsResource.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>
#include <vector>

class PH_API PhRigidBodyComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRigidBodyComponent3d();
  ~PhRigidBodyComponent3d() override;

  PhRigidBodyComponent3d(const PhRigidBodyComponent3d &) = delete;
  PhRigidBodyComponent3d &operator=(const PhRigidBodyComponent3d &) = delete;

  PhPhysicsBodyMotion getMotionType() const;
  void setMotionType(PhPhysicsBodyMotion motionType);

  // Posed from outside for as long as something running says so (a robot
  // following its servos), whatever the motion type: kinematic to physics, and
  // not saved, so the scene's file keeps what the body was authored as.
  bool isPosedFromOutside() const;
  void setPosedFromOutside(bool posed);
  // What physics treats it as: the motion type, or kinematic while so posed.
  PhPhysicsBodyMotion getEffectiveMotionType() const;

  float getMass() const;
  void setMass(float mass);

  // Explicit mass distribution. A zeroed inertia diagonal leaves it to be
  // derived from the collision shapes, which is the usual case.
  PhVector3f getCenterOfMass() const;
  void setCenterOfMass(const PhVector3f &center);
  PhVector3f getInertiaDiagonal() const;
  void setInertiaDiagonal(const PhVector3f &inertia);
  PhQuaternionf getInertiaRotation() const;
  void setInertiaRotation(const PhQuaternionf &rotation);

  PhVector3f getLinearVelocity() const;
  void setLinearVelocity(const PhVector3f &velocity);

  PhVector3f getAngularVelocity() const;
  void setAngularVelocity(const PhVector3f &velocity);

  float getGravityScale() const;
  void setGravityScale(float gravityScale);

  float getLinearDamping() const;
  void setLinearDamping(float damping);

  float getAngularDamping() const;
  void setAngularDamping(float damping);

  uint32_t getLockFlags() const;
  void setLockFlags(uint32_t flags);

  bool getContinuousCollision() const;
  void setContinuousCollision(bool enabled);

  bool getSleepEnabled() const;
  void setSleepEnabled(bool enabled);

  // Starts at rest and stays there until something wakes it.
  bool getStartAsleep() const;
  void setStartAsleep(bool asleep);

  // Ids of the rigid bodies this one never collides with, whatever their
  // layers say. Stated on either body of a pair.
  const std::vector<std::string> &getCollisionExclusions() const;
  void setCollisionExclusions(std::vector<std::string> bodies);

  PhPhysicsFluidModel getFluidModel() const;
  void setFluidModel(PhPhysicsFluidModel model);

  float getBuoyancyScale() const;
  void setBuoyancyScale(float value);

  float getBluntDrag() const;
  void setBluntDrag(float value);
  float getSlenderDrag() const;
  void setSlenderDrag(float value);
  float getFluidAngularDrag() const;
  void setFluidAngularDrag(float value);
  float getKuttaLift() const;
  void setKuttaLift(float value);

  // The ellipsoid the medium acts on, in the body's frame, when that is not
  // the colliders themselves. Zero semi-axes leave it to the colliders.
  PhVector3f getFluidSemiAxes() const;
  void setFluidSemiAxes(const PhVector3f &semiAxes);
  PhVector3f getFluidCenter() const;
  void setFluidCenter(const PhVector3f &center);
  PhQuaternionf getFluidRotation() const;
  void setFluidRotation(const PhQuaternionf &rotation);

  // Backend-specific behaviour of the body, such as a passive force model
  // only one engine has. Ignored by a backend it was not written for.
  PhRef<PhPhysicsSettingsResource> getSettings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);
  float getMagnusLift() const;
  void setMagnusLift(float value);

  // Density/viscosity describe the surrounding medium; the world aggregates
  // them at snapshot time.
  float getFluidDensity() const;
  void setFluidDensity(float density);

  float getFluidViscosity() const;
  void setFluidViscosity(float viscosity);
};
