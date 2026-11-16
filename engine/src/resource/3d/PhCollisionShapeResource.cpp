#include "resource/3d/PhCollisionShapeResource.hpp"

#include "core/PhLog.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshSimplify.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"

#include <algorithm>
#include <mutex>

struct PhCollisionShapeResource::Impl {
  PhCollisionShapeType shapeType = PhCollisionShapeType::Box;
  PhVector3f halfExtents{0.5f, 0.5f, 0.5f};
  float radius = 0.5f;
  float height = 1.0f;
  PhRef<PhMesh3dResource> mesh;
  float simplifyError = 0.0f;

  // The simplified mesh and what it was made from. Snapshots are built on
  // each scene's own thread, and a shape may be shared between scenes.
  mutable std::mutex collisionMutex;
  mutable std::weak_ptr<const PhMesh3d> collisionSource;
  mutable float collisionError = 0.0f;
  mutable std::shared_ptr<const PhMesh3d> collisionMesh;
};

PhCollisionShapeResource::PhCollisionShapeResource()
    : _impl(std::make_unique<Impl>()) {}

PhCollisionShapeResource::~PhCollisionShapeResource() = default;

PhCollisionShapeType PhCollisionShapeResource::getShapeType() const {
  return _impl->shapeType;
}

void PhCollisionShapeResource::setShapeType(PhCollisionShapeType type) {
  if (_impl->shapeType == type)
    return;
  _impl->shapeType = type;
  markDirty();
  notifyPropertyChanged("shapeType");
}

PhVector3f PhCollisionShapeResource::getHalfExtents() const {
  return _impl->halfExtents;
}

void PhCollisionShapeResource::setHalfExtents(const PhVector3f &halfExtents) {
  PhVector3f clamped(std::max(0.0f, halfExtents.x()),
                     std::max(0.0f, halfExtents.y()),
                     std::max(0.0f, halfExtents.z()));
  if (_impl->halfExtents == clamped)
    return;
  _impl->halfExtents = clamped;
  markDirty();
  notifyPropertyChanged("halfExtents");
}

float PhCollisionShapeResource::getRadius() const { return _impl->radius; }

void PhCollisionShapeResource::setRadius(float radius) {
  radius = std::max(0.0f, radius);
  if (_impl->radius == radius)
    return;
  _impl->radius = radius;
  markDirty();
  notifyPropertyChanged("radius");
}

float PhCollisionShapeResource::getHeight() const { return _impl->height; }

void PhCollisionShapeResource::setHeight(float height) {
  height = std::max(0.0f, height);
  if (_impl->height == height)
    return;
  _impl->height = height;
  markDirty();
  notifyPropertyChanged("height");
}

PhRef<PhMesh3dResource> PhCollisionShapeResource::getMesh() const {
  return _impl->mesh;
}

void PhCollisionShapeResource::setMesh(PhRef<PhMesh3dResource> mesh) {
  _impl->mesh = std::move(mesh);
  markDirty();
  notifyPropertyChanged("mesh");
}

float PhCollisionShapeResource::getSimplifyError() const {
  return _impl->simplifyError;
}

void PhCollisionShapeResource::setSimplifyError(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->simplifyError == metres)
    return;
  _impl->simplifyError = metres;
  markDirty();
  notifyPropertyChanged("simplifyError");
}

std::shared_ptr<const PhMesh3d>
PhCollisionShapeResource::getCollisionMesh() const {
  auto *resource = _impl->mesh.get();
  std::shared_ptr<const PhMesh3d> source =
      resource ? resource->getMesh() : nullptr;
  const float error = _impl->simplifyError;
  if (!source || error <= 0.0f)
    return source;

  std::lock_guard<std::mutex> lock(_impl->collisionMutex);
  if (_impl->collisionMesh && _impl->collisionError == error &&
      _impl->collisionSource.lock() == source)
    return _impl->collisionMesh;
  auto simplified = phSimplifyCollisionMesh(source, error);
  if (simplified != source)
    PH_LOG_INFO("Collision shape '{}': {} triangles collide as {} (within "
                "{} mm)",
                getName().empty() ? getId() : getName(),
                (source->getIndexCount() ? source->getIndexCount()
                                         : source->getVertexCount()) /
                    3,
                simplified->getIndexCount() / 3, error * 1000.0f);
  _impl->collisionSource = source;
  _impl->collisionError = error;
  _impl->collisionMesh = std::move(simplified);
  return _impl->collisionMesh;
}

PH_REGISTRATION {
  PhEnum<PhCollisionShapeType>("CollisionShapeType")
      .module("Resource")
      .value("Box", PhCollisionShapeType::Box)
      .value("Sphere", PhCollisionShapeType::Sphere)
      .value("Capsule", PhCollisionShapeType::Capsule)
      .value("Cylinder", PhCollisionShapeType::Cylinder)
      .value("Ellipsoid", PhCollisionShapeType::Ellipsoid)
      .value("Plane", PhCollisionShapeType::Plane)
      .value("ConvexHull", PhCollisionShapeType::ConvexHull)
      .value("TriangleMesh", PhCollisionShapeType::TriangleMesh)
      .value("HeightField", PhCollisionShapeType::HeightField);

  PhType<PhCollisionShapeResource>("CollisionShapeResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Physics")
      .constructor<>()
      .base_class<PhResource>()
      .property("shapeType", &PhCollisionShapeResource::getShapeType,
                &PhCollisionShapeResource::setShapeType)
      .property("halfExtents", &PhCollisionShapeResource::getHalfExtents,
                &PhCollisionShapeResource::setHalfExtents)
      .property("radius", &PhCollisionShapeResource::getRadius,
                &PhCollisionShapeResource::setRadius)
      .property("height", &PhCollisionShapeResource::getHeight,
                &PhCollisionShapeResource::setHeight)
      .property("mesh", &PhCollisionShapeResource::getMesh,
                &PhCollisionShapeResource::setMesh)
      .meta(PhMeta::NoClaim, true)
      .property("simplifyError", &PhCollisionShapeResource::getSimplifyError,
                &PhCollisionShapeResource::setSimplifyError)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.0001)
      .meta(PhMeta::Decimals, 4)
      .meta(PhMeta::Description,
            "How far a mesh shape may stray from its mesh, in metres, to "
            "collide with far fewer triangles. 0 keeps every one.");
}
