#pragma once

#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>

class PhMesh3d;
class PhMesh3dResource;
struct PhDistanceField;

class PH_API PhCollisionShapeResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCollisionShapeResource();
  ~PhCollisionShapeResource() override;

  PhCollisionShapeResource(const PhCollisionShapeResource &) = delete;
  PhCollisionShapeResource &
  operator=(const PhCollisionShapeResource &) = delete;

  PhCollisionShapeType shapeType() const;
  void setShapeType(PhCollisionShapeType type);

  PhVector3f halfExtents() const;
  void setHalfExtents(const PhVector3f &halfExtents);

  float radius() const;
  void setRadius(float radius);

  float height() const;
  void setHeight(float height);

  PhRef<PhMesh3dResource> mesh() const;
  void setMesh(PhRef<PhMesh3dResource> mesh);

  // How far a mesh shape may stray from its mesh, in metres, to collide with
  // far fewer triangles (phSimplifyCollisionMesh). 0 keeps every one. A part
  // modelled for its looks -- a CAD export, a scan -- has more than any solver
  // wants: half a millimetre is invisible on a robot and takes it from
  // hundreds of thousands to a few thousand.
  float simplifyError() const;
  void setSimplifyError(float metres);

  // The geometry a backend collides with: the mesh, simplified as above.
  // Made once per mesh and kept. Null for a shape without a mesh.
  std::shared_ptr<const PhMesh3d> collisionMesh() const;

  // What particles and smoke meet a mesh shape by, made in the background: the
  // last one there is, and null before the first and for the other shapes.
  std::shared_ptr<const PhDistanceField> distanceField() const;
};
