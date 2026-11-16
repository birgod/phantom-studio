#pragma once

#include <physics/PhPhysicsWorld.hpp>

#include <memory>

class PhJoltWorld : public PhPhysicsWorld {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhJoltWorld(const PhPhysicsWorldDesc &desc);
  ~PhJoltWorld() override;

  PhJoltWorld(const PhJoltWorld &) = delete;
  PhJoltWorld &operator=(const PhJoltWorld &) = delete;
  PhJoltWorld(PhJoltWorld &&) = delete;
  PhJoltWorld &operator=(PhJoltWorld &&) = delete;

  void rebuild(const PhPhysicsSceneSnapshot &snapshot) override;
  void syncFromScene(const PhPhysicsSceneSnapshot &snapshot) override;
  void step(double fixedDt) override;
  void writeBack(PhPhysicsWriteBack &out) override;

  PhPhysicsRaycastResult raycast(const PhPhysicsRaycastQuery &query) override;
  std::vector<PhPhysicsContactEvent> drainContactEvents() override;
};
