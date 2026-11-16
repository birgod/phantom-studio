#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhPhysicsSettingsResource.hpp"
#include "resource/PhResource.hpp"

class PH_API PhPhysicsMaterialResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPhysicsMaterialResource();
  ~PhPhysicsMaterialResource() override;

  PhPhysicsMaterialResource(const PhPhysicsMaterialResource &) = delete;
  PhPhysicsMaterialResource &
  operator=(const PhPhysicsMaterialResource &) = delete;

  float getFriction() const;
  void setFriction(float friction);
  int getContactDimensions() const;
  void setContactDimensions(int dimensions);

  // Resistance to spinning in place and to rolling, respectively. Zero on both
  // is a frictionless-rotation contact: a ball never stops rolling.
  float getTorsionalFriction() const;
  void setTorsionalFriction(float friction);
  float getRollingFriction() const;
  void setRollingFriction(float friction);

  float getRestitution() const;
  void setRestitution(float restitution);

  float getDensity() const;
  void setDensity(float density);

  // Contact tuning for whichever backend runs this material. Serialized inline,
  // so a material keeps it without anyone authoring a separate asset.
  PhRef<PhPhysicsSettingsResource> getSettings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);
};
