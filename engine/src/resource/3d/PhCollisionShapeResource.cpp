#include "resource/3d/PhCollisionShapeResource.hpp"

#include "core/PhLog.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshSimplify.hpp"
#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhDistanceField.hpp"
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

  mutable std::mutex fieldMutex;
  mutable PhDistanceFieldBaker field;
};

PhCollisionShapeResource::PhCollisionShapeResource()
    : _impl(std::make_unique<Impl>()) {}

PhCollisionShapeResource::~PhCollisionShapeResource() = default;

PhCollisionShapeType PhCollisionShapeResource::shapeType() const {
  return _impl->shapeType;
}

void PhCollisionShapeResource::setShapeType(PhCollisionShapeType type) {
  if (_impl->shapeType == type)
    return;
  _impl->shapeType = type;
  markDirty();
  notifyPropertyChanged("shapeType");
}

PhVector3f PhCollisionShapeResource::halfExtents() const {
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

float PhCollisionShapeResource::radius() const { return _impl->radius; }

void PhCollisionShapeResource::setRadius(float radius) {
  radius = std::max(0.0f, radius);
  if (_impl->radius == radius)
    return;
  _impl->radius = radius;
  markDirty();
  notifyPropertyChanged("radius");
}

float PhCollisionShapeResource::height() const { return _impl->height; }

void PhCollisionShapeResource::setHeight(float height) {
  height = std::max(0.0f, height);
  if (_impl->height == height)
    return;
  _impl->height = height;
  markDirty();
  notifyPropertyChanged("height");
}

PhRef<PhMesh3dResource> PhCollisionShapeResource::mesh() const {
  return _impl->mesh;
}

void PhCollisionShapeResource::setMesh(PhRef<PhMesh3dResource> mesh) {
  _impl->mesh = std::move(mesh);
  markDirty();
  notifyPropertyChanged("mesh");
}

float PhCollisionShapeResource::simplifyError() const {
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
PhCollisionShapeResource::collisionMesh() const {
  auto *resource = _impl->mesh.get();
  std::shared_ptr<const PhMesh3d> source =
      resource ? resource->mesh() : nullptr;
  const float error = _impl->simplifyError;
  if (!source || error <= 0.0f)
    return source;

  std::lock_guard<std::mutex> lock(_impl->collisionMutex);
  if (_impl->collisionMesh && _impl->collisionError == error &&
      _impl->collisionSource.lock() == source)
    return _impl->collisionMesh;
  auto simplified = phSimplifyCollisionMesh(source, error);
  if (simplified != source)
    PH_LOG_INFO(
        "Collision shape '{}': {} triangles collide as {} (within "
        "{} mm)",
        name().empty() ? id() : name(),
        (source->indexCount() ? source->indexCount() : source->vertexCount()) /
            3,
        simplified->indexCount() / 3, error * 1000.0f);
  _impl->collisionSource = source;
  _impl->collisionError = error;
  _impl->collisionMesh = std::move(simplified);
  return _impl->collisionMesh;
}

std::shared_ptr<const PhDistanceField>
PhCollisionShapeResource::distanceField() const {
  const bool hull = _impl->shapeType == PhCollisionShapeType::ConvexHull;
  if (!hull && _impl->shapeType != PhCollisionShapeType::TriangleMesh)
    return nullptr;
  auto mesh = collisionMesh();
  std::lock_guard<std::mutex> lock(_impl->fieldMutex);
  return _impl->field.of(mesh, hull);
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
      .typeMeta(PhMeta::Category, "Physics")
      .constructor<>()
      .base<PhResource>()
      .property("shapeType", &PhCollisionShapeResource::shapeType,
                &PhCollisionShapeResource::setShapeType)
      .property("halfExtents", &PhCollisionShapeResource::halfExtents,
                &PhCollisionShapeResource::setHalfExtents)
      .property("radius", &PhCollisionShapeResource::radius,
                &PhCollisionShapeResource::setRadius)
      .property("height", &PhCollisionShapeResource::height,
                &PhCollisionShapeResource::setHeight)
      .property("mesh", &PhCollisionShapeResource::mesh,
                &PhCollisionShapeResource::setMesh)
      .meta(PhMeta::NoLease)
      .property("simplifyError", &PhCollisionShapeResource::simplifyError,
                &PhCollisionShapeResource::setSimplifyError)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.0001)
      .meta(PhMeta::Decimals, 4)
      .meta(PhMeta::Description,
            "How far a mesh shape may stray from its mesh, in metres, to "
            "collide with far fewer triangles. 0 keeps every one.");
}
