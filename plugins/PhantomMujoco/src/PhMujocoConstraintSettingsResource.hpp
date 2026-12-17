#pragma once

#include <resource/3d/PhPhysicsSettingsResource.hpp>

// MuJoCo's solver reference and impedance for one unilateral constraint -- how
// soft it is and how its stiffness varies with violation. Contacts, joint
// limits and tendon limits all speak this vocabulary and no other engine does,
// so it rides on whatever states the constraint as backend-specific settings.
//
// Defaults are MuJoCo's own, so an untouched resource changes nothing.
class PhMujocoConstraintSettingsResource : public PhPhysicsSettingsResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMujocoConstraintSettingsResource();
  ~PhMujocoConstraintSettingsResource() override;

  PhMujocoConstraintSettingsResource(
      const PhMujocoConstraintSettingsResource &) = delete;
  PhMujocoConstraintSettingsResource &
  operator=(const PhMujocoConstraintSettingsResource &) = delete;

  // solref: time constant (seconds) and damping ratio. A negative pair states
  // stiffness and damping directly, which is MuJoCo's own convention and how a
  // model asks for a perfectly elastic constraint.
  float timeConstant() const;
  void setTimeConstant(float seconds);
  float dampingRatio() const;
  void setDampingRatio(float ratio);

  // solimp: impedance at zero violation, at full violation, the width over
  // which it varies, and the shape of that variation.
  float minImpedance() const;
  void setMinImpedance(float impedance);
  float maxImpedance() const;
  void setMaxImpedance(float impedance);
  float impedanceWidth() const;
  void setImpedanceWidth(float width);
  float impedanceMidpoint() const;
  void setImpedanceMidpoint(float midpoint);
  float impedancePower() const;
  void setImpedancePower(float power);
};
