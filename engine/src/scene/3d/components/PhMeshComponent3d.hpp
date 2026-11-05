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
  // What is drawn, on the CPU: the mesh as a soft body, a skin or blend
  // shapes on this node move it, else the mesh itself. What reads the
  // geometry's vertices (picking, raycasts) reads this; what is saved is
  // getMesh().
  PhMesh3dResource *getDrawnMesh() const;
  // What the draw passes draw: the drawn mesh, or where a skin bends it on
  // the GPU, the buffer it bends it into -- whose vertices the CPU never sees
  // (getDrawnMesh bends a copy on the CPU when asked).
  PhMesh3dResource *getRenderMesh() const;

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
    PhVector2f uv = PhVector2f::Zero();
  };
  SurfaceHit pickSurface(const PhPickContext &context) const;

protected:
  void onLoad() override;
  void onUnload() override;
};
