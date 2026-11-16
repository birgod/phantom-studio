#pragma once

#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhPhysicsSettingsResource.hpp"
#include "scene/3d/PhComponent3d.hpp"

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

  PhPhysicsCollisionFilterMode getCollisionFilterMode() const;
  void setCollisionFilterMode(PhPhysicsCollisionFilterMode mode);

  // Ambient fluid the world's bodies and deformables can interact with
  // (0 density = none). Rigid bodies opt in via PhRigidBodyComponent3d.
  float getFluidDensity() const;
  void setFluidDensity(float density);
  float getFluidViscosity() const;
  void setFluidViscosity(float viscosity);
  PhVector3f getFluidVelocity() const;
  void setFluidVelocity(const PhVector3f &velocity);

  // Physics backend for this world. Empty follows the engine default, which is
  // what lets one scene run on different backends per machine.
  const std::string &getProviderName() const;
  void setProviderName(const std::string &name);

  // Newline-separated backends currently registered, for the property panel's
  // dropdown. Leads with an empty entry, which is "follow the engine default".
  std::string getProviderOptions() const;

  // Tuning for whichever backend runs this world. Serialized inline, so a world
  // keeps its solver settings without anyone having to author an asset.
  PhRef<PhPhysicsSettingsResource> getSettings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);
};
