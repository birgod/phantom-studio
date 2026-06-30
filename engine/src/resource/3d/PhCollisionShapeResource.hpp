#pragma once

#include "PhApi.hpp"
#include "PhPhysicsTypes.hpp"
#include "PhRef.hpp"
#include "PhResource.hpp"
#include "PhVector.hpp"

class PhMesh3dResource;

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

  PhCollisionShapeType getShapeType() const;
  void setShapeType(PhCollisionShapeType type);

  PhVector3f getHalfExtents() const;
  void setHalfExtents(const PhVector3f &halfExtents);

  float getRadius() const;
  void setRadius(float radius);

  float getHeight() const;
  void setHeight(float height);

  PhSharedRef<PhMesh3dResource> getMesh() const;
  void setMesh(PhSharedRef<PhMesh3dResource> mesh);
};
