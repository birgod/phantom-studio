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

  float friction() const;
  void setFriction(float friction);
  int contactDimensions() const;
  void setContactDimensions(int dimensions);

  // Resistance to spinning in place and to rolling, respectively. Zero on both
  // is a frictionless-rotation contact: a ball never stops rolling.
  float torsionalFriction() const;
  void setTorsionalFriction(float friction);
  float rollingFriction() const;
  void setRollingFriction(float friction);

  float restitution() const;
  void setRestitution(float restitution);

  float density() const;
  void setDensity(float density);

  // Contact tuning for whichever backend runs this material. Serialized inline,
  // so a material keeps it without anyone authoring a separate asset.
  PhRef<PhPhysicsSettingsResource> settings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);
};
