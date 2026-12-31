#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/components/physics/PhSimulatedShape3d.hpp"

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

class PhTextureResource;

// What it is made of, and with that how it is worked out.
enum class PhSoftBodyKind {
  Cloth, // the first four: the surface of the mesh
  Silk,
  Leather,
  Rubber,
  Cushion, // these two: what is within it
  Jelly,
  Rope, // the way it is longest
};

// Which of it stays where the node is.
enum class PhSoftBodyHold {
  Nothing,
  Top,     // its upper edge
  Area,    // what is in a box
  Picture, // where a picture on it is white
};

// Makes the Mesh beside it soft: it hangs, folds, is squeezed and blown about.
// What it is made of is chosen, and its weight and stiffness follow from that
// and its size. The mesh is not touched: what is drawn is made of it, with its
// texture coordinates and materials, for as long as the scene plays.
//
// The points a solver moves are made of the mesh as it stands when the scene
// starts (PhSoftMesh), in the world: the node may be moved then, and what is
// held goes with it, while the rest follows.
class PH_API PhSoftBodyComponent3d : public PhComponent3d,
                                     public PhSimulatedShape3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr int MostPoints = 20000;

  PhSoftBodyComponent3d();
  ~PhSoftBodyComponent3d() override;

  PhSoftBodyKind kind() const;
  void setKind(PhSoftBodyKind kind);
  // How much stiffer than usual for it, and how much heavier.
  float stiffness() const;
  void setStiffness(float times);
  float weight() const;
  void setWeight(float times);
  // How far its points keep from what they touch.
  float thickness() const;
  void setThickness(float metres);
  float damping() const;
  void setDamping(float perSecond);
  float friction() const;
  void setFriction(float friction);
  bool meetsItself() const;
  void setMeetsItself(bool meets);
  // How many points are worked out, at most; 0 for what suits its kind.
  int pointCount() const;
  void setPointCount(int points);

  PhSoftBodyHold hold() const;
  void setHold(PhSoftBodyHold hold);
  // What is held goes with this node; with none, the component's own.
  PhRef<PhNode3d> heldBy() const;
  void setHeldBy(PhRef<PhNode3d> node);
  // The box lies about this node, or the component's own.
  PhRef<PhNode3d> holdWhere() const;
  void setHoldWhere(PhRef<PhNode3d> node);
  PhVector3f holdSize() const;
  void setHoldSize(const PhVector3f &size);
  PhRef<PhTextureResource> holdPicture() const;
  void setHoldPicture(PhRef<PhTextureResource> picture);

  uint32_t layer() const;
  void setLayer(uint32_t layer);
  uint32_t mask() const;
  void setMask(uint32_t mask);
  uint32_t forceMask() const override;
  void setForceMask(uint32_t mask);

  // Back to how the mesh stands, to start anew.
  void reset();
  PhDiagnostic status() const;

  // ── For the scene ──────────────────────────────────────────────────────
  bool changesMesh() const override { return true; }
  uint64_t described() override;
  std::optional<PhPhysicsDeformableDesc> describe() override;
  std::optional<PhPhysicsBodyDesc> holder() const override;
  std::vector<PhVector3f> worldVertices() const override;
  bool isCalled(std::string_view shapeId) const override;
  void applyWorldVertices(const std::vector<PhVector3f> &vertices) override;
  PhMesh3dResource *deformedMesh() const override;

  void renderGizmo(const PhEditorDrawContext &context) override;

protected:
  void onUpdate(double deltaTime) override;
  void onStop() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
  bool makeShape() override;
};
