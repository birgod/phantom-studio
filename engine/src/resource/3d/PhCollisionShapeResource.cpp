#include "resource/3d/PhCollisionShapeResource.hpp"

#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshSimplify.hpp"
#include "core/PhObjectMeta.hpp"
#include "physics/PhCollisionShapeSize.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhDistanceField.hpp"
#include "render/PhHeightField.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

struct PhCollisionShapeResource::SizedField {
  PhVector3f size{1.0f, 1.0f, 1.0f};
  PhCollisionShapeSize made;
  PhDistanceFieldBaker field;
};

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
  mutable std::vector<std::weak_ptr<SizedField>> sizedFields;

  PhRef<PhTextureResource> heightMap;
  float middle = 0.5f;
  // The ground, and what it was read from.
  struct Ground {
    std::shared_ptr<const PhImage> picture;
    PhVector2f half{0.0f, 0.0f};
    float height = 0.0f;
    float middle = 0.0f;
    bool operator==(const Ground &) const = default;
  };
  mutable std::mutex groundMutex;
  mutable Ground groundOf;
  mutable std::shared_ptr<const PhHeightField> ground;

  // What is drawn (collideWith), as it was given and as it is met.
  bool goesByDrawn = false;
  std::shared_ptr<const PhMesh3d> drawnAs, drawn;
  bool drawnAsHull = false;
  std::shared_ptr<const PhHeightField> drawnGround;
};

namespace {
// Corners of a height field each way: of a picture that stays, and of one that
// may be another at any moment.
constexpr uint32_t kMostCorners = 513;
constexpr uint32_t kMostMovingCorners = 257;
// Of ground that is drawn, whose corners it has.
constexpr uint32_t kMostDrawnCorners = 1025;
} // namespace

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

PhRef<PhTextureResource> PhCollisionShapeResource::heightMap() const {
  return _impl->heightMap;
}

void PhCollisionShapeResource::setHeightMap(PhRef<PhTextureResource> picture) {
  if (_impl->heightMap.get() == picture.get())
    return;
  _impl->heightMap = std::move(picture);
  markDirty();
  notifyPropertyChanged("heightMap");
}

float PhCollisionShapeResource::middle() const { return _impl->middle; }

void PhCollisionShapeResource::setMiddle(float level) {
  if (_impl->middle == level)
    return;
  _impl->middle = level;
  markDirty();
  notifyPropertyChanged("middle");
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

void PhCollisionShapeResource::collideWith(std::shared_ptr<const PhMesh3d> mesh,
                                           bool asHull) {
  if (_impl->goesByDrawn && _impl->drawnAs == mesh &&
      _impl->drawnAsHull == asHull)
    return;
  _impl->goesByDrawn = true;
  _impl->drawnAs = mesh;
  _impl->drawnAsHull = asHull;
  _impl->drawnGround =
      mesh && !asHull ? PhHeightField::read(*mesh, kMostDrawnCorners) : nullptr;
  // Without a mesh it is a ground that is not there, which is met by nothing.
  _impl->shapeType = asHull && mesh ? PhCollisionShapeType::ConvexHull
                     : _impl->drawnGround || !mesh
                         ? PhCollisionShapeType::HeightField
                         : PhCollisionShapeType::TriangleMesh;
  _impl->drawn = _impl->drawnGround ? nullptr : std::move(mesh);
}

std::shared_ptr<const PhMesh3d>
PhCollisionShapeResource::collisionMesh() const {
  if (_impl->goesByDrawn)
    return _impl->drawn;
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

std::shared_ptr<const PhDistanceField> PhCollisionShapeResource::distanceField(
    const PhVector3f &size, std::shared_ptr<SizedField> &held) const {
  if (size == PhVector3f(1.0f, 1.0f, 1.0f)) {
    held.reset();
    return distanceField();
  }
  const bool hull = _impl->shapeType == PhCollisionShapeType::ConvexHull;
  if (!hull && _impl->shapeType != PhCollisionShapeType::TriangleMesh)
    return nullptr;
  const auto mesh = collisionMesh();
  std::lock_guard<std::mutex> lock(_impl->fieldMutex);
  // One at a time, as the baker does it, while it grows.
  if (!held || (held->size != size && !held->field.isBusy())) {
    held.reset();
    auto &all = _impl->sizedFields;
    std::erase_if(all, [](const auto &one) { return one.expired(); });
    for (const auto &one : all)
      if (auto there = one.lock(); there && there->size == size)
        held = std::move(there);
    if (!held) {
      held = std::make_shared<SizedField>();
      held->size = size;
      all.push_back(held);
    }
  }
  return held->field.of(held->made.mesh(mesh, held->size), hull);
}

std::shared_ptr<const PhHeightField>
PhCollisionShapeResource::heightField() const {
  if (_impl->goesByDrawn)
    return _impl->drawnGround;
  auto *picture = _impl->heightMap.get();
  if (_impl->shapeType != PhCollisionShapeType::HeightField || !picture)
    return nullptr;
  const Impl::Ground now{picture->acquireImage(),
                         {_impl->halfExtents.x(), _impl->halfExtents.z()},
                         _impl->height,
                         _impl->middle};
  if (!now.picture)
    return nullptr;
  std::lock_guard<std::mutex> lock(_impl->groundMutex);
  if (!(_impl->groundOf == now)) {
    _impl->ground = PhHeightField::read(
        *now.picture, now.half, now.height, now.middle,
        picture->isLive() ? kMostMovingCorners : kMostCorners);
    _impl->groundOf = now;
  }
  return _impl->ground;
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
      .property("heightMap", &PhCollisionShapeResource::heightMap,
                &PhCollisionShapeResource::setHeightMap)
      .meta(PhMeta::EditorVisibleWhen, "shapeType")
      .meta(PhMeta::EditorVisibleEquals, "HeightField")
      .meta(PhMeta::Description,
            "How bright it is says how high the ground is, over the Half "
            "Extents along x and z: white is the Height above black. A plane "
            "as large with a Displace of this picture and that amount looks "
            "the same. One the processor can read: a file or a camera, and "
            "not one that is drawn. Particles, smoke and rigid bodies meet it. "
            "Its own Rigid Body is static or kinematic: a ground does not "
            "fall.")
      .property("middle", &PhCollisionShapeResource::middle,
                &PhCollisionShapeResource::setMiddle)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "shapeType")
      .meta(PhMeta::EditorVisibleEquals, "HeightField")
      .meta(PhMeta::Description,
            "How bright the picture is where the ground is at the node.")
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
