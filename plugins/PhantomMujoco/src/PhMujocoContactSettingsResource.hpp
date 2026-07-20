#pragma once

#include <PhPhysicsSettingsResource.hpp>

// MuJoCo's per-contact solver reference and impedance -- how soft a contact is
// and how its stiffness varies with penetration. Other engines model contact
// response differently enough that there is no shared form, so this rides on a
// physics material as backend-specific settings.
//
// Defaults are MuJoCo's own, so an untouched resource changes nothing.
class PhMujocoContactSettingsResource : public PhPhysicsSettingsResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMujocoContactSettingsResource();
  ~PhMujocoContactSettingsResource() override;

  PhMujocoContactSettingsResource(const PhMujocoContactSettingsResource &) =
      delete;
  PhMujocoContactSettingsResource &
  operator=(const PhMujocoContactSettingsResource &) = delete;

  // solref: contact time constant (seconds) and damping ratio.
  float getTimeConstant() const;
  void setTimeConstant(float seconds);
  float getDampingRatio() const;
  void setDampingRatio(float ratio);

  // solimp: impedance at zero penetration, at full penetration, the width over
  // which it varies, and the shape of that variation.
  float getMinImpedance() const;
  void setMinImpedance(float impedance);
  float getMaxImpedance() const;
  void setMaxImpedance(float impedance);
  float getImpedanceWidth() const;
  void setImpedanceWidth(float width);
  float getImpedanceMidpoint() const;
  void setImpedanceMidpoint(float midpoint);
  float getImpedancePower() const;
  void setImpedancePower(float power);
};
