#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhPhysicsSettingsResource.hpp"
#include "scene/3d/PhCachedSimulation3d.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PH_API PhRigidBodyComponent3d : public PhComponent3d,
                                      public PhCachedSimulation3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRigidBodyComponent3d();
  ~PhRigidBodyComponent3d() override;

  PhRigidBodyComponent3d(const PhRigidBodyComponent3d &) = delete;
  PhRigidBodyComponent3d &operator=(const PhRigidBodyComponent3d &) = delete;

  PhPhysicsBodyMotion motionType() const;
  void setMotionType(PhPhysicsBodyMotion motionType);

  // Posed from outside for as long as something running says so (a robot
  // following its servos), whatever the motion type: kinematic to physics, and
  // not saved, so the scene's file keeps what the body was authored as.
  bool isPosedFromOutside() const;
  void setPosedFromOutside(bool posed);
  // What physics treats it as: the motion type, or kinematic while so posed.
  PhPhysicsBodyMotion effectiveMotionType() const;
  // Another whenever something of the body is, but its velocities: those are
  // others in every step.
  uint64_t authoredRevision() const;

  // ── PhCachedSimulation3d ──────────────────────────────────────────────────
  std::string_view recordKind() const override { return "Body"; }
  uint32_t recordStride() const override;
  // One that falls, and is not beside a Copy Bodies, whose copies do.
  bool isSimulated() const override;
  Record takeRecord(const PhMatrix4f &fromWorld) override;
  // Replayed it still pushes others about.
  void setReplayed(bool replayed) override;
  bool showRecord(const Replay &replay) override;

  float mass() const;
  void setMass(float mass);

  // Explicit mass distribution. A zeroed inertia diagonal leaves it to be
  // derived from the collision shapes, which is the usual case.
  PhVector3f centerOfMass() const;
  void setCenterOfMass(const PhVector3f &center);
  PhVector3f inertiaDiagonal() const;
  void setInertiaDiagonal(const PhVector3f &inertia);
  PhQuaternionf inertiaRotation() const;
  void setInertiaRotation(const PhQuaternionf &rotation);

  PhVector3f linearVelocity() const;
  void setLinearVelocity(const PhVector3f &velocity);

  PhVector3f angularVelocity() const;
  void setAngularVelocity(const PhVector3f &velocity);

  float gravityScale() const;
  void setGravityScale(float gravityScale);

  // Bits: the Particle Forces of the scene that share one of them (its group)
  // move this body as they move particles. None to begin with.
  uint32_t forceMask() const;
  void setForceMask(uint32_t mask);

  float linearDamping() const;
  void setLinearDamping(float damping);

  float angularDamping() const;
  void setAngularDamping(float damping);

  uint32_t lockFlags() const;
  void setLockFlags(uint32_t flags);

  bool continuousCollision() const;
  void setContinuousCollision(bool enabled);

  bool sleepEnabled() const;
  void setSleepEnabled(bool enabled);

  // Starts at rest and stays there until something wakes it.
  bool startAsleep() const;
  void setStartAsleep(bool asleep);

  // Ids of the rigid bodies this one never collides with, whatever their
  // layers say. Stated on either body of a pair.
  const std::vector<std::string> &collisionExclusions() const;
  void setCollisionExclusions(std::vector<std::string> bodies);

  PhPhysicsFluidModel fluidModel() const;
  void setFluidModel(PhPhysicsFluidModel model);

  float buoyancyScale() const;
  void setBuoyancyScale(float value);

  float bluntDrag() const;
  void setBluntDrag(float value);
  float slenderDrag() const;
  void setSlenderDrag(float value);
  float fluidAngularDrag() const;
  void setFluidAngularDrag(float value);
  float kuttaLift() const;
  void setKuttaLift(float value);

  // The ellipsoid the medium acts on, in the body's frame, when that is not
  // the colliders themselves. Zero semi-axes leave it to the colliders.
  PhVector3f fluidSemiAxes() const;
  void setFluidSemiAxes(const PhVector3f &semiAxes);
  PhVector3f fluidCenter() const;
  void setFluidCenter(const PhVector3f &center);
  PhQuaternionf fluidRotation() const;
  void setFluidRotation(const PhQuaternionf &rotation);

  // Backend-specific behaviour of the body, such as a passive force model
  // only one engine has. Ignored by a backend it was not written for.
  PhRef<PhPhysicsSettingsResource> settings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);
  float magnusLift() const;
  void setMagnusLift(float value);

  // Density/viscosity describe the surrounding medium; the world aggregates
  // them at snapshot time.
  float fluidDensity() const;
  void setFluidDensity(float density);

  float fluidViscosity() const;
  void setFluidViscosity(float viscosity);

protected:
  void onPropertyChanged(std::string_view property,
                         std::string_view above) override;
};
