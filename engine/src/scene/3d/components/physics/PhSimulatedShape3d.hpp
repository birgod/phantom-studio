#pragma once

#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhCachedSimulation3d.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

class PhMesh3dResource;

// A component whose mesh bends as physics has it: described to the scene's
// physics world as points, and drawn as they come back from it.
class PH_API PhSimulatedShape3d : public PhCachedSimulation3d {
public:
  // Another number each time describe() has something else to say. Asked before
  // each step, and before the others: it is made ready by this.
  virtual uint64_t described() = 0;
  // As the physics world is to have it; nothing while there is none of it, or
  // a recording says where its points are.
  virtual std::optional<PhPhysicsDeformableDesc> describe() = 0;
  // What its points are pinned to where that is no Rigid Body of the scene: a
  // body that collides with nothing and goes where it is put.
  virtual std::optional<PhPhysicsBodyDesc> holder() const {
    return std::nullopt;
  }
  // Which of the scene's Particle Forces pull its points, each where it is: a
  // bit for each group.
  virtual uint32_t forceMask() const = 0;
  // Where its points are now.
  virtual std::vector<PhVector3f> worldVertices() const = 0;
  // Whether a result by this id is of it, as it was last described.
  virtual bool isCalled(std::string_view shapeId) const = 0;
  virtual void applyWorldVertices(const std::vector<PhVector3f> &vertices) = 0;
  // As it is now: what the node's mesh component draws in place of its own
  // (PhMeshComponent3d::drawnMesh); null for that one.
  virtual PhMesh3dResource *deformedMesh() const = 0;

  // ── PhCachedSimulation3d ──────────────────────────────────────────────────
  std::string_view recordKind() const override { return "Points"; }
  uint32_t recordStride() const override { return 3; }
  Record takeRecord(const PhMatrix4f &fromWorld) override;
  void setReplayed(bool replayed) override { _isReplayed = replayed; }
  bool showRecord(const Replay &replay) override;

protected:
  bool isReplayed() const { return _isReplayed; }
  // Has the points ready, where they are made of something. False without.
  virtual bool makeShape() { return true; }

private:
  bool _isReplayed = false;
};
