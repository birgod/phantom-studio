#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"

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

  float getRestitution() const;
  void setRestitution(float restitution);

  float getDensity() const;
  void setDensity(float density);
};
