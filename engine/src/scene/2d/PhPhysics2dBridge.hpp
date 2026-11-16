#pragma once

#include "physics/PhPhysics2d.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhScene2d;

/**
 * @brief A 2D scene's physics, while it plays
 *
 * Collect -> describe -> apply, as a 3D scene's: each frame it gathers the
 * bodies, colliders and joints of the tree into a snapshot, builds the world
 * from it when something in it was edited (the components' physicsVersion,
 * what is in the tree), steps it in fixed steps, writes the moving bodies back
 * to their nodes and hands the contacts to the components of the nodes that
 * touched.
 *
 * Moving a node by hand while playing moves its body there (a teleport); a
 * kinematic body's node is where its body goes.
 */
class PH_API PhPhysics2dBridge {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhPhysics2dBridge(PhScene2d &scene);
  ~PhPhysics2dBridge();

  PhPhysics2dBridge(const PhPhysics2dBridge &) = delete;
  PhPhysics2dBridge &operator=(const PhPhysics2dBridge &) = delete;

  void start();
  void stop();
  // The scene's frame: as many fixed steps as `deltaTime` holds.
  void update(double deltaTime);
  bool isRunning() const;

  // The nearest collider from `origin` along `direction`, up to `distance`,
  // of those whose layer `mask` takes; nothing while not playing.
  PhPhysics2dRayHit raycast(const PhVector2f &origin,
                            const PhVector2f &direction, float distance,
                            uint32_t mask) const;

  // What it built the last time, for a test or a tool to look at.
  const PhPhysics2dSnapshot &snapshot() const;
};
