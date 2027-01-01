#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhMesh3d;
class PhMesh3dResource;
class PhNode3d;
class PhSkin3dResource;

// How a vertex follows the joints it is weighted to.
enum class PhSkinMethod : uint8_t {
  // Their matrices blended: cheap, and a joint twisted half a turn pinches
  // the skin (a wrist turned, an elbow bent far).
  Linear,
  // Their turns blended as dual quaternions: the skin keeps its volume as it
  // twists and bends (scale, if any, still blended linearly).
  DualQuaternion,
};

// Bends this node's mesh (PhMeshComponent3d) with a skeleton: each vertex
// follows the joints its influences name, weighted (`method`).
// The joints are ordinary nodes found by path under `skeleton` -- move one with
// the gizmo, an animation or IK, and the mesh follows.
//
// The mesh component keeps the mesh it was given; what is drawn, shadowed,
// picked and outlined is the deformed copy (PhMeshComponent3d::drawnMesh).
// Saved is the skin and the skeleton, never a deformed vertex.
//
// Bent once per step after everything that moves joints and before anything
// is drawn (PhScene3d::updateContent), and only when a joint moved: on the GPU
// by a compute shader where there is one (`gpu`), every draw pass reading the
// bent buffer as any mesh; else on the CPU.
class PH_API PhSkinComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSkinComponent3d();
  ~PhSkinComponent3d() override;

  PhSkinComponent3d(const PhSkinComponent3d &) = delete;
  PhSkinComponent3d &operator=(const PhSkinComponent3d &) = delete;

  bool changesMesh() const override { return true; }

  PhRef<PhSkin3dResource> skin() const;
  void setSkin(PhRef<PhSkin3dResource> skin);
  // The node the skin's joint paths are under: the model's root.
  PhRef<PhNode3d> skeleton() const;
  void setSkeleton(PhRef<PhNode3d> skeleton);

  // Binds the mesh, as it lies now, to the bones under the skeleton as they are
  // now, in place of the skin: how much each vertex follows each of them comes
  // from where they are in it (phBoneWeights), worked out on a thread of its
  // own. Of the bones of a model that has a skin, those that the skin follows;
  // else every node with nothing on it, but for those at the skeleton's origin
  // that only hold the others. False where there is none, which status() tells.
  bool bind();
  // Empty when it can.
  std::string whyNotBind() const;
  // Back to the skin.
  void unbind();
  bool isBound() const;
  // What bind() found, which is what is saved: the bones by their paths under
  // the skeleton, and the 16 numbers of each one's inverse bind matrix.
  const std::vector<std::string> &boundJoints() const;
  void setBoundJoints(const std::vector<std::string> &paths);
  const std::vector<float> &boundAt() const;
  void setBoundAt(const std::vector<float> &matrices);

  // What bends the mesh: the skin, or what bind() made.
  PhRef<PhSkin3dResource> usedSkin() const;
  // The mesh before it is bent, with its influences: of the skin's are those of
  // the mesh. Null while they are still worked out.
  std::shared_ptr<const PhMesh3d> restMesh() const;

  PhSkinMethod method() const;
  void setMethod(PhSkinMethod method);
  // Bend on the GPU (a compute shader) where there is one.
  bool gpu() const;
  void setGpu(bool gpu);

  // The mesh as the joints bend it, on the CPU; null until it has been, or
  // when it cannot be (no skin or skeleton, a joint missing, a mesh without
  // influences). Bent on the GPU, it is made here when first asked for after
  // each bend -- for what reads the mesh on the CPU (picking).
  PhMesh3dResource *skinnedMesh() const;
  // The mesh bent on the GPU, its vertices written by a compute shader and
  // never read back: what is drawn (PhMeshComponent3d::renderMesh). Null
  // when bent on the CPU.
  PhMesh3dResource *gpuSkinnedMesh() const;
  // Brings the deformed mesh up to where the joints are. Done by the scene,
  // in the late content pass; what the GPU does of it is sent with the others'
  // (PhMeshBends3d).
  void deform();
  void lateUpdateContent() override { deform(); }

  // Why the mesh is not bent, or that it is.
  PhDiagnostic status() const;

protected:
  void onLoad() override;
  void onUnload() override;
};
