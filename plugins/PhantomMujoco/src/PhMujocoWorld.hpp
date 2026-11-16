#pragma once

#include <physics/PhPhysicsWorld.hpp>

#include <memory>

class PhMujocoWorld : public PhPhysicsWorld {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhMujocoWorld(const PhPhysicsWorldDesc &desc);
  ~PhMujocoWorld() override;

  PhMujocoWorld(const PhMujocoWorld &) = delete;
  PhMujocoWorld &operator=(const PhMujocoWorld &) = delete;
  PhMujocoWorld(PhMujocoWorld &&) = delete;
  PhMujocoWorld &operator=(PhMujocoWorld &&) = delete;

  void rebuild(const PhPhysicsSceneSnapshot &snapshot) override;
  void syncFromScene(const PhPhysicsSceneSnapshot &snapshot) override;
  void step(double fixedDt) override;
  void writeBack(PhPhysicsWriteBack &out) override;

  PhPhysicsRaycastResult raycast(const PhPhysicsRaycastQuery &query) override;
  std::vector<PhPhysicsContactEvent> drainContactEvents() override;
};
