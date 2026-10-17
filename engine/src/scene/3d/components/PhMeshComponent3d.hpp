#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhRef.hpp"
#include <memory>

class PhMesh3dResource;

// Geometry source. Holds the mesh a node draws; PhMeshRendererComponent3d on the
// same node reads it and supplies materials/rendering (Unity MeshFilter split).
// Owns editor picking since that is a property of the geometry, not the draw.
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

  // Editor pick: AABB broad phase then triangle raycast in local space.
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

  // The nearest triangle under the ray, as pick() finds it, and the material
  // slot it is drawn with: its sub-mesh's, or 0 for a mesh without sub-meshes.
  // Solid geometry only: lines have no surface, and miss (t < 0).
  struct SurfaceHit {
    float t = -1.0f;
    uint32_t materialSlot = 0;
  };
  SurfaceHit pickSurface(const PhPickContext &context) const;

protected:
  void onLoad() override;
  void onUnload() override;
};
