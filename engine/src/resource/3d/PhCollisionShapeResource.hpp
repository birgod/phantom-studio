#pragma once

#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>

class PhMesh3d;
class PhMesh3dResource;
class PhTextureResource;
struct PhDistanceField;
struct PhHeightField;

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

  // The ground of a height field: how bright the picture is says how high it
  // is, over `halfExtents` along x and z. From black to white is `height`, and
  // y is 0 where it is as bright as `middle`. It is what Displace makes of a
  // plane as large, with that amount and middle.
  PhRef<PhTextureResource> heightMap() const;
  void setHeightMap(PhRef<PhTextureResource> picture);
  float middle() const;
  void setMiddle(float level);

  // How far a mesh shape may stray from its mesh, in metres, to collide with
  // far fewer triangles (phSimplifyCollisionMesh). 0 keeps every one. A part
  // modelled for its looks -- a CAD export, a scan -- has more than any solver
  // wants: half a millimetre is invisible on a robot and takes it from
  // hundreds of thousands to a few thousand.
  float simplifyError() const;
  void setSimplifyError(float metres);

  // Collides with this mesh, whatever the properties say: as a hull round it,
  // or as it is; ground as a height field. Null for nothing. For a collider
  // that goes by what is drawn (PhColliderComponent3d::drawnMesh); no change is
  // told of.
  void collideWith(std::shared_ptr<const PhMesh3d> mesh, bool asHull);

  // The geometry a backend collides with: the mesh, simplified as above.
  // Made once per mesh and kept. Null for a shape without a mesh.
  std::shared_ptr<const PhMesh3d> collisionMesh() const;

  // What particles and smoke meet a mesh shape by, made in the background: the
  // last one there is, and null before the first and for the other shapes.
  std::shared_ptr<const PhDistanceField> distanceField() const;
  // And a height field by, of its picture as it is now. Null for the other
  // shapes, and for a picture the processor cannot read.
  std::shared_ptr<const PhHeightField> heightField() const;
  // The distance field of a mesh `size` times as large. `held` is the caller's,
  // to begin with nothing, and keeps it from one time to the next: all who ask
  // for a size have the same one.
  struct SizedField;
  std::shared_ptr<const PhDistanceField>
  distanceField(const PhVector3f &size,
                std::shared_ptr<SizedField> &held) const;
};
