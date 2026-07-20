#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhVector.hpp"
#include <memory>
#include <string>

// A physics simulation world. Bodies, colliders and joints belong to the world
// of their nearest ancestor carrying this component, falling back to the first
// world in the scene; a scene without one does not simulate.
//
// Worlds are independent: contacts and constraints never cross between them, so
// a scene can run several (a robot on one backend, set dressing on another)
// without a solver having to reconcile them. What a world cannot do is split
// one simulation across two backends.
//
// Backend-specific tuning does not live here -- it belongs on a settings
// resource the world points at, so the engine stays free of any one provider's
// vocabulary.
class PH_API PhPhysicsWorldComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPhysicsWorldComponent3d();
  ~PhPhysicsWorldComponent3d() override;

  PhPhysicsWorldComponent3d(const PhPhysicsWorldComponent3d &) = delete;
  PhPhysicsWorldComponent3d &
  operator=(const PhPhysicsWorldComponent3d &) = delete;

  PhVector3f getGravity() const;
  void setGravity(const PhVector3f &gravity);

  int getSubsteps() const;
  void setSubsteps(int substeps);

  bool getDeterministic() const;
  void setDeterministic(bool deterministic);

  // Ambient fluid the world's bodies can be buoyed and dragged by (0 density =
  // none). Bodies opt in individually via PhRigidBodyComponent3d.
  float getFluidDensity() const;
  void setFluidDensity(float density);
  float getFluidViscosity() const;
  void setFluidViscosity(float viscosity);

  // Physics backend for this world. Empty follows the engine default, which is
  // what lets one scene run on different backends per machine.
  const std::string &getProviderName() const;
  void setProviderName(const std::string &name);
};
