#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhCachedSimulation3d.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhManyBodies3d.hpp"

#include <memory>
#include <span>
#include <string_view>
#include <vector>

struct PhFigureBodies3d;

// Gives the figure under the node a body that can fall. What it is made of
// comes from its meshes (PhFigureBodies3d): a capsule to each bone, each on the
// one above it, bending as far as a person's do, or as far as any do on a
// figure that is none.
//
// While it is up it goes where its animation has it, and pushes what is in its
// way. Once it falls (`falls`, or struck hard enough) it goes on as fast as it
// was moving, and the scene's physics has it; what shows is laid over the
// animation (PhPoseOverride3d), which plays on under it and is what it gets up
// into. The bodies are no nodes, as Copy Bodies' are none.
class PH_API PhRagdollComponent3d : public PhComponent3d,
                                    public PhManyBodies3d,
                                    public PhCachedSimulation3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRagdollComponent3d();
  ~PhRagdollComponent3d() override;

  // Whether physics has it. Off again, it gets up.
  bool falls() const;
  void setFalls(bool falls);
  // The blow that makes it fall, in N s; 0 for none.
  float fallsWhenHit() const;
  void setFallsWhenHit(float impulse);
  // Seconds from where it lies to where the animation has it.
  float standUpSeconds() const;
  void setStandUpSeconds(float seconds);
  // Takes the node to where it lies first, rather than it back to the node.
  bool standsUpWhereItLies() const;
  void setStandsUpWhereItLies(bool where);

  // All of it, in kg; 0 for as heavy as water would be.
  float mass() const;
  void setMass(float mass);
  // How fast its joints stop turning by themselves, a second.
  float stiffness() const;
  void setStiffness(float stiffness);
  float friction() const;
  void setFriction(float friction);
  // Arms against the trunk, and legs against each other.
  bool hitsItself() const;
  void setHitsItself(bool hits);
  // Whether it is there for others while it is up.
  bool pushes() const;
  void setPushes(bool pushes);
  uint32_t layer() const;
  void setLayer(uint32_t layer);
  uint32_t mask() const;
  void setMask(uint32_t mask);
  uint32_t forceMask() const;
  void setForceMask(uint32_t mask);

  void fall() { setFalls(true); }
  void standUp() { setFalls(false); }

  // Physics has it, or it is getting up.
  bool isDown() const;
  int bodyCount() const;
  PhDiagnostic status() const;
  // What it is made of, as of now.
  const PhFigureBodies3d &figure();

  void onUpdateContent() override;
  void peelPose() override;

  // ── PhManyBodies3d ───────────────────────────────────────────────────────
  bool standsForNode() const override { return false; }
  uint32_t ownForces() const override { return forceMask(); }
  Told describe(const PhPhysicsBodyDesc &body,
                std::vector<Part> parts) const override;
  Motion motionOf(std::string_view bodyId) const override;
  void strike(std::span<const Strike> strikes, const Results &results) override;
  void apply(std::span<const PhPhysicsBodyWriteBack *const> bodies) override;
  void present(float share) override;

  // ── PhCachedSimulation3d ─────────────────────────────────────────────────
  std::string_view recordKind() const override { return "Ragdoll"; }
  uint32_t recordStride() const override;
  Record takeRecord(const PhMatrix4f &fromWorld) override;
  void setReplayed(bool replayed) override;
  bool showRecord(const Replay &replay) override;

protected:
  void onUpdate(double deltaTime) override;
  void onStop() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
