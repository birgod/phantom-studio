#pragma once

#include "core/PhDiagnostic.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMeshCopySettings.hpp"
#include "scene/3d/PhCachedSimulation3d.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// What each copy collides with when no Collider says.
enum class PhCopyBodyShape {
  Box,    // round the mesh
  Sphere, // round the mesh
  Hull,   // the mesh, with its hollows filled
};

// Which copies stay where they stand until they are let go, glued as they are.
enum class PhCopyBodyHold {
  Nothing,
  Bottom, // those lowest
  Top,    // those highest
  Rim,    // those round the edge, as a window's in its frame
};

// Makes each copy of the Mesh Copies beside it a body of its own: they fall,
// pile up and are knocked about. The Rigid Body beside it says how heavy they
// are and how they move, and the Colliders beside it what shape they have, for
// each copy rather than for the node; both go by the copy's size.
//
// Dynamic, a copy starts where Mesh Copies has it stand and is physics' from
// then on; one that comes to be shown later starts then. Kinematic and Static,
// they stay where they stand, and push or hold up what meets them there.
//
// With glue, copies that touch hang together, as the pieces of a wall that is
// whole: what hangs together is one body, until it is struck harder than the
// glue holds. Then it falls apart there, and what struck it goes on with what
// the glue did not take of it.
//
// The bodies are no nodes: they are described to the scene's physics world, and
// come back from it, under ids of this component's own.
class PH_API PhCopyBodiesComponent3d : public PhComponent3d,
                                       public PhCachedSimulation3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // Those after stand where they stand. Physics takes a time for each.
  static constexpr int MostBodies = 5000;

  // A Collider beside this one, as the scene tells of it.
  struct Part {
    PhPhysicsColliderDesc collider;
    PhCollisionShapeDesc shape;
    // Made here, of the copies that are this one of the shapes copied.
    uint32_t copied = 0;
  };
  struct Told {
    std::vector<PhPhysicsBodyDesc> bodies;
    std::vector<PhPhysicsColliderDesc> colliders;
    std::vector<PhCollisionShapeDesc> shapes; // no two of one id
    std::vector<PhPhysicsKick> kicks;
  };
  // A body as a step began.
  struct Motion {
    bool isFree = false; // physics moves it
    PhVector3f linear{0.0f, 0.0f, 0.0f};
    PhVector3f angular{0.0f, 0.0f, 0.0f};
  };
  // What one of these bodies was struck with, and how that was before.
  struct Strike {
    const PhPhysicsHit *hit = nullptr;
    Motion other;
  };
  using Results =
      std::unordered_map<std::string_view, const PhPhysicsBodyWriteBack *>;

  PhCopyBodiesComponent3d();
  ~PhCopyBodiesComponent3d() override;

  PhCopyBodyShape shape() const;
  void setShape(PhCopyBodyShape shape);

  // What the glue between two that touch takes before it goes, in N s: 1 kg
  // that comes with 1 m/s and stops brings 1. 0 for no glue.
  float strength() const;
  void setStrength(float strength);
  bool hasGlue() const { return strength() > 0.0f; }
  // How much of a blow comes through from each to the next.
  float spread() const;
  void setSpread(float spread);
  // How near to each other they touch, in metres.
  float within() const;
  void setWithin(float within);
  PhCopyBodyHold hold() const;
  void setHold(PhCopyBodyHold hold);
  // All the glue goes at once, and nothing is held any more.
  void shatter();

  // All of them back to where they stand, to start anew.
  void reset();

  int bodyCount() const;
  // How many lumps they hang together in; as many as there are without glue.
  int lumpCount() const;
  PhDiagnostic status() const;

  // ── For the scene ──────────────────────────────────────────────────────
  // The id of the component a body belongs to; empty for one that is a node's.
  static std::string_view ownerOf(std::string_view bodyId);
  // The bodies as they are now, each like `body`, with `parts` for a shape.
  Told describe(const PhPhysicsBodyDesc &body, std::vector<Part> parts) const;
  // One of its bodies as it is now.
  Motion motionOf(std::string_view bodyId) const;
  // Before apply(), of the same step.
  void strike(std::span<const Strike> strikes, const Results &results);
  // Where a step of physics left them.
  void apply(std::span<const PhPhysicsBodyWriteBack *const> bodies);
  // One is no more, and is not shown, until all start anew or it is hidden and
  // shown again.
  void end(std::string_view bodyId);
  // Shows them so much of the way from the step before to the last one.
  void present(float share);

  // How the copies are to be drawn, in the world; null for where they stand.
  // Another list whenever they moved.
  std::shared_ptr<const std::vector<PhMeshCopy>> drawn() const;

  // ── PhCachedSimulation3d ──────────────────────────────────────────────────
  std::string_view recordKind() const override { return "Copies"; }
  uint32_t recordStride() const override;
  bool isSimulated() const override;
  Record takeRecord(const PhMatrix4f &fromWorld) override;
  // Replayed each is a body by itself, which pushes others about.
  void setReplayed(bool replayed) override;
  bool showRecord(const Replay &replay) override;

protected:
  void onUpdate(double deltaTime) override;
  void onStop() override;
  void onEnabledChanged(bool enabled) override;
};
