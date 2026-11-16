#pragma once

#include "core/PhDiagnostic.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhNode2d;

/**
 * @brief What the 2D physics of a scene is built from
 *
 * The world, bodies, colliders and joints share one thing: an edit to one
 * changes the world the scene's physics has to build. `physicsVersion()`
 * counts those edits -- what the physics writes back (where a body went, how
 * fast) is not one, and does not count.
 */
class PH_API PhPhysicsComponent2d : public PhComponent2d {
public:
  PhPhysicsComponent2d();
  ~PhPhysicsComponent2d() override;

  uint64_t physicsVersion() const { return _physicsVersion; }

  // The world's frame of `node` as the physics sees it: where, and which way
  // it turns (radians); its scale is not part of it.
  static PhVector2f worldPositionOf(const PhNode2d &node);
  static float worldAngleOf(const PhNode2d &node);

protected:
  // An edit: counted and announced.
  void authored(const char *property);

private:
  uint64_t _physicsVersion = 0;
};

// The world's settings, on any node of the scene (the first found is the
// scene's). Without one, a scene with bodies gets the defaults.
class PH_API PhPhysicsWorldComponent2d : public PhPhysicsComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPhysicsWorldComponent2d();
  ~PhPhysicsWorldComponent2d() override;

  // A registered 2D backend; empty is the first registered.
  const std::string &getProviderName() const;
  void setProviderName(const std::string &name);
  std::string getProviderOptions() const;
  PhVector2f getGravity() const;
  void setGravity(const PhVector2f &gravity);
  // Seconds of one step; the scene steps as many as its time took.
  float getTimeStep() const;
  void setTimeStep(float seconds);
  int getSubSteps() const;
  void setSubSteps(int count);

  // What runs, and why not.
  PhDiagnostic getStatus() const;
  void setStatus(PhDiagnostic status);
};
