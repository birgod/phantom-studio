#pragma once

#include "core/PhDiagnostic.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMeshCopySettings.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// What each copy collides with when no Collider says.
enum class PhCopyBodyShape {
  Box,    // round the mesh
  Sphere, // round the mesh
  Hull,   // the mesh, with its hollows filled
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
// The bodies are no nodes: they are described to the scene's physics world, and
// come back from it, under ids of this component's own.
class PH_API PhCopyBodiesComponent3d : public PhComponent3d {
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
  };

  PhCopyBodiesComponent3d();
  ~PhCopyBodiesComponent3d() override;

  PhCopyBodyShape shape() const;
  void setShape(PhCopyBodyShape shape);

  // All of them back to where they stand, to start anew.
  void reset();

  int bodyCount() const;
  PhDiagnostic status() const;

  // ── For the scene ──────────────────────────────────────────────────────
  // The id of the component a body belongs to; empty for one that is a node's.
  static std::string_view ownerOf(std::string_view bodyId);
  // The bodies as they are now, each like `body`, with `parts` for a shape.
  Told describe(const PhPhysicsBodyDesc &body, std::vector<Part> parts) const;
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

protected:
  void onUpdate(double deltaTime) override;
  void onStop() override;
  void onEnabledChanged(bool enabled) override;
};
