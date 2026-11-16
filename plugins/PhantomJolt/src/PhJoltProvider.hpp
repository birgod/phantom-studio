#pragma once

#include <physics/PhPhysicsProvider.hpp>

class PhJoltProvider : public PhPhysicsProvider {
public:
  std::string name() const override;
  PhPhysicsCapabilities capabilities() const override;
  std::unique_ptr<PhPhysicsWorld>
  createWorld(const PhPhysicsWorldDesc &desc) override;
};
