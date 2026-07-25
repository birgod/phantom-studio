#include "PhCollisionShapeResource.hpp"
#include "PhMesh3dResource.hpp"
#include "PhReflection.hpp"
#include <algorithm>

struct PhCollisionShapeResource::Impl {
  PhCollisionShapeType shapeType = PhCollisionShapeType::Box;
  PhVector3f halfExtents{0.5f, 0.5f, 0.5f};
  float radius = 0.5f;
  float height = 1.0f;
  PhSharedRef<PhMesh3dResource> mesh;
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

PhSharedRef<PhMesh3dResource> PhCollisionShapeResource::getMesh() const {
  return _impl->mesh;
}

void PhCollisionShapeResource::setMesh(PhSharedRef<PhMesh3dResource> mesh) {
  _impl->mesh = std::move(mesh);
  markDirty();
  notifyPropertyChanged("mesh");
}

PH_REGISTRATION {
  PhEnum<PhCollisionShapeType>("PhCollisionShapeType")
      .module("Phantom.Resource")
      .value("Box", PhCollisionShapeType::Box)
      .value("Sphere", PhCollisionShapeType::Sphere)
      .value("Capsule", PhCollisionShapeType::Capsule)
      .value("Cylinder", PhCollisionShapeType::Cylinder)
      .value("Ellipsoid", PhCollisionShapeType::Ellipsoid)
      .value("Plane", PhCollisionShapeType::Plane)
      .value("ConvexHull", PhCollisionShapeType::ConvexHull)
      .value("TriangleMesh", PhCollisionShapeType::TriangleMesh)
      .value("HeightField", PhCollisionShapeType::HeightField);

  PhType<PhCollisionShapeResource>("PhCollisionShapeResource")
      .module("Phantom.Resource")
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
                &PhCollisionShapeResource::setMesh);
}
