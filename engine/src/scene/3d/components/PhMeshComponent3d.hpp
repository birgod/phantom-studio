#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <limits>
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

  void setMesh(PhRef<PhMesh3dResource> mesh);
  PhRef<PhMesh3dResource> mesh() const;
  // What is drawn, on the CPU: the mesh as a soft body, a skin or blend
  // shapes on this node move it and its modifiers change it
  // (PhMeshModifierComponent3d), else the mesh itself. What reads the
  // geometry's vertices (picking, raycasts) reads this; what is saved is
  // mesh(). Null where the node above draws it (PhMeshPartsComponent3d).
  PhMesh3dResource *drawnMesh() const;
  // The same before the modifiers.
  PhMesh3dResource *unmodifiedMesh() const;
  // What the draw passes draw: the drawn mesh, or where a skin bends it on
  // the GPU, the buffer it bends it into -- whose vertices the CPU never sees
  // (drawnMesh bends a copy on the CPU when asked).
  PhMesh3dResource *renderMesh() const;
  // Nothing beside it, or on the node above, has a say in those three
  // (PhComponent3d::changesMesh): they are mesh().
  bool isDrawnAsItIs() const;

  // Editor pick: AABB broad phase then triangle raycast in local space.
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;
  PhTouch3d touch(const PhPictureRay3d &ray) const override;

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
  // The same of a mesh by itself, along a ray in its own space; the normal is
  // in that space too, and as long as it comes.
  static SurfaceHit
  raycast(const PhMesh3dResource &mesh, const PhVector3f &origin,
          const PhVector3f &direction,
          float farthest = std::numeric_limits<float>::infinity());

protected:
};
