#pragma once

#include "physics/PhPhysics2d.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/components/PhPhysicsComponent2d.hpp"

#include <memory>
#include <vector>

/**
 * @brief Makes its node a body the 2D physics moves
 *
 * Its shapes are the colliders on its node and on the nodes below it, down to
 * the next body. A collider with no body above it is part of the world, which
 * does not move.
 *
 * While the scene plays, the physics moves the node (Dynamic), the node moves
 * the body (Kinematic: move the node, and what it pushes is pushed), or
 * neither moves (Static). Velocities and the push methods act at once on the
 * playing body; edits to the rest rebuild the world.
 */
class PH_API PhRigidBodyComponent2d : public PhPhysicsComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRigidBodyComponent2d();
  ~PhRigidBodyComponent2d() override;

  PhBody2dMotion motion() const;
  void setMotion(PhBody2dMotion motion);
  // Above zero, the mass whatever the colliders' densities make it.
  float mass() const;
  void setMass(float mass);
  float gravityScale() const;
  void setGravityScale(float scale);
  // Bits: the Particle Forces of the scene that share one of them (its group)
  // move it. None at first.
  uint32_t forceMask() const;
  void setForceMask(uint32_t mask);
  float linearDamping() const;
  void setLinearDamping(float damping);
  float angularDamping() const;
  void setAngularDamping(float damping);
  bool fixedRotation() const;
  void setFixedRotation(bool fixed);
  bool bullet() const;
  void setBullet(bool bullet);
  bool sleepEnabled() const;
  void setSleepEnabled(bool enabled);

  // Where it starts, and -- while it plays -- how fast it is going (world
  // units and degrees per second). Set while playing, it is set at once.
  PhVector2f linearVelocity() const;
  void setLinearVelocity(const PhVector2f &velocity);
  float angularVelocity() const;
  void setAngularVelocity(float degreesPerSecond);

  // While playing: forces act over the next step, impulses at once. A point is
  // in the world; without one, at the centre of mass.
  void applyForce(const PhVector2f &force);
  void applyForceAt(const PhVector2f &force, const PhVector2f &point);
  void applyImpulse(const PhVector2f &impulse);
  void applyImpulseAt(const PhVector2f &impulse, const PhVector2f &point);
  void applyTorque(float torque);
  void applyAngularImpulse(float impulse);

  // While playing: how many shapes touch it, and whether it is awake.
  int contactCount() const;
  bool isAwake() const;

  // --- The scene's physics --------------------------------------------------

  // Whether the playing world has it: pushes are kept for it only then.
  void setLive(bool live);
  // What it was told since the last step.
  std::vector<PhPhysics2dPush> takePushes();
  // Where the physics says it is going; not an edit.
  void receiveState(const PhPhysics2dBodyState &state);
  void addContacts(int delta);
};
