#pragma once

#include "physics/PhPhysicsTypes.hpp"
#include "physics/PhPhysicsWorld.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PH_API PhPhysicsProvider {
public:
  virtual ~PhPhysicsProvider() = default;

  virtual std::string name() const = 0;
  virtual PhPhysicsCapabilities capabilities() const = 0;
  virtual std::unique_ptr<PhPhysicsWorld>
  createWorld(const PhPhysicsWorldDesc &desc) = 0;
};
