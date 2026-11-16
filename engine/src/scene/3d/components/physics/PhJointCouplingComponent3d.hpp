#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <array>
#include <memory>

class PhJointComponent3d;
class PhPhysicsSettingsResource;

// A bilateral equality coupling two joint coordinates by a polynomial:
// qpos[jointA] = polycoef(qpos[jointB]) -- A follows B, as MuJoCo's joint1
// follows joint2 and every backend reads it. It expresses a parallel linkage or
// a mechanical gearing between degrees of freedom -- MuJoCo's
// <equality><joint>. With no second joint it constrains the first alone to the
// constant term. Lives on the model root, like a tendon, since it is not owned
// by one body.
class PH_API PhJointCouplingComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhJointCouplingComponent3d();
  ~PhJointCouplingComponent3d() override;

  PhJointCouplingComponent3d(const PhJointCouplingComponent3d &) = delete;
  PhJointCouplingComponent3d &
  operator=(const PhJointCouplingComponent3d &) = delete;

  PhRef<PhJointComponent3d> getJointA() const;
  void setJointA(PhRef<PhJointComponent3d> joint);

  PhRef<PhJointComponent3d> getJointB() const;
  void setJointB(PhRef<PhJointComponent3d> joint);

  // Polynomial coefficients c0..c4 of qpos[A] = c0 + c1*x + c2*x^2 + ..., where
  // x is qpos[B] measured from B's reference. Only c0/c1 are portable to
  // non-native backends; higher terms are honoured by MuJoCo alone.
  const std::array<float, 5> &getPolycoef() const;
  void setPolycoef(const std::array<float, 5> &polycoef);

  // Backend-specific tuning of how stiffly the coupling is enforced. Ignored
  // by a backend it was not written for.
  PhRef<PhPhysicsSettingsResource> getSettings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);
};
