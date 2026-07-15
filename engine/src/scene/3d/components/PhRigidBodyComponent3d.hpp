#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhPhysicsTypes.hpp"
#include "PhVector.hpp"
#include <memory>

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

  float getMass() const;
  void setMass(float mass);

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

  // Ambient-fluid buoyancy + drag (e.g. a balloon in air). density/viscosity
  // describe the surrounding medium; the world aggregates them at snapshot time.
  bool getFluidInteraction() const;
  void setFluidInteraction(bool enabled);

  float getFluidDensity() const;
  void setFluidDensity(float density);

  float getFluidViscosity() const;
  void setFluidViscosity(float viscosity);
};
