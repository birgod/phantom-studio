#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhRef.hpp"
#include <memory>

class PhMesh3dResource;

// Geometry source. Holds the mesh a node draws; PhMeshRendererComponent3d on
// the same node reads it and supplies materials/rendering (Unity MeshFilter
// split). Owns editor picking since that is a property of the geometry, not the
// draw.
class PH_API PhMeshComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMeshComponent3d();
  ~PhMeshComponent3d() override;

  PhMeshComponent3d(const PhMeshComponent3d &) = delete;
  PhMeshComponent3d &operator=(const PhMeshComponent3d &) = delete;

  void setMesh(PhSharedRef<PhMesh3dResource> mesh);
  PhSharedRef<PhMesh3dResource> getMesh() const;
  // What is drawn: the mesh as a skin on this node bends it
  // (PhSkinComponent3d), else the mesh itself. Everything that draws, shadows,
  // outlines or picks the node's geometry reads this; what is saved is
  // getMesh().
  PhMesh3dResource *getDrawnMesh() const;

  // Editor pick: AABB broad phase then triangle raycast in local space.
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

  // The nearest triangle under the ray, as pick() finds it, the material
  // slot it is drawn with (its sub-mesh's, or 0 for a mesh without
  // sub-meshes) and its face normal in world space, the way its winding faces
  // (out). Solid geometry only: lines have no surface, and miss (t < 0).
  struct SurfaceHit {
    float t = -1.0f;
    uint32_t materialSlot = 0;
    PhVector3f normal = PhVector3f::UnitY();
  };
  SurfaceHit pickSurface(const PhPickContext &context) const;

protected:
  void onLoad() override;
  void onUnload() override;
};
