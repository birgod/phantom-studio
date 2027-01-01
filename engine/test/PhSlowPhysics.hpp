#pragma once

#include <physics/PhPhysicsProvider.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include "PhTestProviders.hpp"

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// A physics backend that solves nothing and takes as long over it as it is
// told, there while this is.
class PhSlowPhysics {
public:
  PhSlowPhysics() { _providers.add(std::make_shared<Provider>(_ms)); }

  void setSolveMs(int ms) { *_ms = ms; }
  static void addWorldTo(PhScene3d &scene) {
    auto world = std::make_shared<PhPhysicsWorldComponent3d>();
    world->setProviderName("slow");
    scene.rootNode()
        ->addChild(std::make_unique<PhNode3d>("World"))
        ->addComponent(world);
  }

private:
  using Ms = std::shared_ptr<std::atomic<int>>;

  class World : public PhPhysicsWorld {
  public:
    explicit World(Ms ms) : _ms(std::move(ms)) {}
    void rebuild(const PhPhysicsSceneSnapshot &) override {}
    void syncFromScene(const PhPhysicsSceneSnapshot &) override {}
    void step(double) override {
      std::this_thread::sleep_for(std::chrono::milliseconds(_ms->load()));
    }
    void writeBack(PhPhysicsWriteBack &) override {}
    PhPhysicsRaycastResult raycast(const PhPhysicsRaycastQuery &) override {
      return {};
    }
    std::vector<PhPhysicsContactEvent> drainContactEvents() override {
      return {};
    }

  private:
    Ms _ms;
  };

  class Provider : public PhPhysicsProvider {
  public:
    explicit Provider(Ms ms) : _ms(std::move(ms)) {}
    std::string name() const override { return "slow"; }
    PhPhysicsCapabilities capabilities() const override { return {}; }
    std::unique_ptr<PhPhysicsWorld>
    createWorld(const PhPhysicsWorldDesc &) override {
      return std::make_unique<World>(_ms);
    }

  private:
    Ms _ms;
  };

  Ms _ms = std::make_shared<std::atomic<int>>(0);
  PhTestProviders _providers;
};
