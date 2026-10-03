#pragma once

#include "PhMujocoConstraintSettingsResource.hpp"

// What a MuJoCo contact has beyond its solver reference and impedance: how
// many friction dimensions it resists, and whose parameters win when two geoms
// meet. It rides on a physics material as backend-specific settings.
//
// Defaults are MuJoCo's own, so an untouched resource changes nothing.
class PhMujocoContactSettingsResource
    : public PhMujocoConstraintSettingsResource {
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

  // condim: how many dimensions of friction a contact resists -- 1
  // frictionless, 3 sliding (the default), 4 adds torsion, 6 adds rolling.
  // Engines that model friction differently have no equivalent, which is why it
  // lives here.
  int getContactDimensions() const;
  void setContactDimensions(int dimensions);

  // gap: how far inside the margin contact is generated but exerts no force.
  float getContactGap() const;
  void setContactGap(float gap);

  // Whose parameters a contact between two geoms uses: the higher priority
  // wins outright, equal priorities blend by solmix.
  int getPriority() const;
  void setPriority(int priority);
  float getSolverMix() const;
  void setSolverMix(float mix);

  // A force pulling the two geoms together while they are within the gap --
  // what holds wet sand in a pile.
  float getAdhesion() const;
  void setAdhesion(float force);
};
