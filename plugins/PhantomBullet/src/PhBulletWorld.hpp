#pragma once

#include <physics/PhPhysicsWorld.hpp>

#include <memory>

class PhBulletWorld : public PhPhysicsWorld {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhBulletWorld(const PhPhysicsWorldDesc &desc);
  ~PhBulletWorld() override;

  PhBulletWorld(const PhBulletWorld &) = delete;
  PhBulletWorld &operator=(const PhBulletWorld &) = delete;
  PhBulletWorld(PhBulletWorld &&) = delete;
  PhBulletWorld &operator=(PhBulletWorld &&) = delete;

  void rebuild(const PhPhysicsSceneSnapshot &snapshot) override;
  void syncFromScene(const PhPhysicsSceneSnapshot &snapshot) override;
  void step(double fixedDt) override;
  void writeBack(PhPhysicsWriteBack &out) override;

  PhPhysicsRaycastResult raycast(const PhPhysicsRaycastQuery &query) override;
  std::vector<PhPhysicsContactEvent> drainContactEvents() override;
};
