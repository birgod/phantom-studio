#pragma once

#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"

#include <vector>

class PH_API PhPhysicsWorld {
public:
  virtual ~PhPhysicsWorld() = default;

  virtual void rebuild(const PhPhysicsSceneSnapshot &snapshot) = 0;
  virtual void syncFromScene(const PhPhysicsSceneSnapshot &snapshot) = 0;
  virtual void step(double fixedDt) = 0;
  virtual void writeBack(PhPhysicsWriteBack &out) = 0;

  virtual PhPhysicsRaycastResult
  raycast(const PhPhysicsRaycastQuery &query) = 0;
  virtual std::vector<PhPhysicsContactEvent> drainContactEvents() = 0;
};
