#include "resource/3d/PhMesh3dResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "codec/3d/PhMeshLevelStore.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshLevels.hpp"
#include "core/PhMeshRays.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "math/PhAABB.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceContainer.hpp"
#include "resource/PhResourceServer.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <optional>
#include <stdexcept>

// One setMesh's worth: the geometry and the GPU buffers made from it, taken
// whole by a View. Replaced, never changed; the buffers go with the last one
// holding it.
struct PhMesh3dResource::Geometry {
  std::shared_ptr<PhMesh3d> mesh;
  bool gpuWritable = false;

  std::mutex gpuMutex;
  std::unique_ptr<PhGpuBuffer> vertexBuffer;
  std::unique_ptr<PhGpuBuffer> indexBuffer;
  std::unique_ptr<PhGpuBuffer> secondTexCoordBuffer;
  std::atomic<bool> gpuReady{false};

  // Coarser ones to be drawn in its place, the finest first; there once
  // `hasLevels` says so.
  struct Level {
    std::shared_ptr<Geometry> geometry;
    float error = 0.0f;
  };
  std::vector<Level> levels;
  std::atomic<bool> hasLevels{false};
  std::atomic<bool> isAskedForLevels{false};
  // It is one of those: nothing reads it but the GPU, unless it is small.
  bool isLevel = false;
  // Of what a file holds; made before anyone else has this.
  std::unique_ptr<const PhMeshCutter> parts;
  // Where they are kept on the disk (phMeshLevelsKey); asked for before anyone
  // else has this.
  std::string levelsKey;

  // For the rays that are sent at it, once there are some.
  std::once_flag raysFlag;
  std::unique_ptr<const PhMeshRays> rays;
  std::atomic<size_t> raysBytes{0};
  std::atomic<bool> hadRay{false};

  // Null: all of its triangles are to be tried. `stays`: it is not likely to be
  // another with every picture. One that may be has to be asked twice, as
  // making them takes as long as one ray does without.
  const PhMeshRays *raysFor(bool stays) {
    constexpr uint32_t kFew = 256;
    if (mesh->indexCount() < kFew * 3 || (!hadRay.exchange(true) && !stays))
      return nullptr;
    std::call_once(raysFlag, [this] {
      rays = std::make_unique<const PhMeshRays>(*mesh);
      raysBytes = rays->bytes();
    });
    return rays.get();
  }

  size_t bytes() const {
    size_t sum = mesh->vertexData().size() + mesh->indexData().size() +
                 mesh->secondTexCoords().size() * sizeof(PhVector2f) +
                 raysBytes + (parts ? parts->bytes() : 0);
    if (hasLevels)
      for (const Level &level : levels)
        sum += level.geometry->bytes();
    return sum;
  }

  ~Geometry() {
    if (vertexBuffer)
      vertexBuffer->destroy();
    if (indexBuffer)
      indexBuffer->destroy();
    if (secondTexCoordBuffer)
      secondTexCoordBuffer->destroy();
  }

  // Made on first ask, on the thread that asks (small, and a View keeps them).
  bool prepare() {
    if (gpuReady)
      return true;
    const std::lock_guard lock(gpuMutex);
    if (gpuReady)
      return true;
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device())
      return false;
    auto *device = gs->device();
    const PhByteArray &vertexData = mesh->vertexData();
    const PhByteArray &indexData = mesh->indexData();
    if (!vertexData.empty() && !vertexBuffer) {
      auto buffer = device->newBuffer();
      buffer->setType(PhGpuBufferType::Vertex);
      buffer->setUsage(PhGpuBufferUsage::Static);
      buffer->setComputeWritable(gpuWritable);
      buffer->setComputeReadable(true);
      buffer->setSize(vertexData.size());
      if (!buffer->create())
        return false;
      buffer->update(vertexData, 0);
      vertexBuffer = std::move(buffer);
    }
    if (!indexData.empty() && !indexBuffer) {
      auto buffer = device->newBuffer();
      buffer->setType(PhGpuBufferType::Index);
      buffer->setUsage(PhGpuBufferUsage::Static);
      buffer->setSize(indexData.size());
      if (!buffer->create())
        return false;
      buffer->update(indexData, 0);
      indexBuffer = std::move(buffer);
    }
    if (mesh->hasSecondTexCoords() && !secondTexCoordBuffer) {
      const auto &all = mesh->secondTexCoords();
      const PhByteArray data(reinterpret_cast<const uint8_t *>(all.data()),
                             all.size() * sizeof(all[0]));
      auto buffer = device->newBuffer();
      buffer->setType(PhGpuBufferType::Vertex);
      buffer->setUsage(PhGpuBufferUsage::Static);
      buffer->setSize(data.size());
      if (!buffer->create())
        return false;
      buffer->update(data, 0);
      secondTexCoordBuffer = std::move(buffer);
    }
    gpuReady = true;
    if (isLevel && mesh->indexCount() > kMostOccluding * 3) {
      mesh->setVertexData({}, mesh->vertexCount());
      mesh->setIndexData({}, mesh->indexCount());
    }
    return true;
  }

  // With fewer triangles there is nothing to gain.
  static constexpr uint32_t kMany = 1500;
  bool mayHaveLevels() const {
    return !gpuWritable && mesh->topology() == PhMesh3d::Topology::Triangles &&
           mesh->indexCount() >= kMany * 3;
  }

  void takeLevels(std::vector<PhMeshLevel> made) {
    for (PhMeshLevel &level : made) {
      auto own = std::make_shared<Geometry>();
      own->mesh = std::move(level.mesh);
      own->isLevel = true;
      own->parts = PhMeshCutter::of(*own->mesh);
      levels.push_back({std::move(own), level.error});
    }
    hasLevels = true;
  }

  // Those made before, while only the caller has this: a large scene is not
  // drawn whole even once.
  void readLevels() {
    if (!mayHaveLevels())
      return;
    levelsKey = phMeshLevelsKey(*mesh);
    if (auto kept = phReadMeshLevels(levelsKey)) {
      isAskedForLevels = true;
      takeLevels(std::move(*kept));
    }
  }

  // On a loading thread, and not to the end where it is gone meanwhile.
  static void makeLevels(const std::shared_ptr<Geometry> &geometry) {
    if (geometry->isAskedForLevels.exchange(true))
      return;
    auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
    if (!resources)
      return;
    resources->runInBackground(
        [mesh = geometry->mesh, of = std::weak_ptr(geometry)] {
          auto made = phMakeMeshLevels(*mesh, [&] { return !of.expired(); });
          const auto geometry = of.lock();
          if (!geometry)
            return;
          if (!geometry->levelsKey.empty())
            phKeepMeshLevels(geometry->levelsKey, made);
          geometry->takeLevels(std::move(made));
        });
  }
};

struct PhMesh3dResource::Impl {
  mutable std::mutex mutex;
  std::shared_ptr<Geometry> current;
  // The geometry is its container's, read from the file (setMeshFromOwner).
  std::atomic<bool> fromOwner{false};
  // ... and was let go: the container's to put back.
  std::atomic<bool> released{false};
  bool gpuWritable = false;
  std::optional<PhAABB> bounds;

  std::shared_ptr<Geometry> geometry() const {
    const std::lock_guard lock(mutex);
    return current;
  }
};

PhMesh3dResource::View::operator bool() const { return _geometry != nullptr; }

const PhMesh3d &PhMesh3dResource::View::mesh() const {
  return *_geometry->mesh;
}

const void *PhMesh3dResource::View::shape() const {
  return _vertices ? static_cast<const void *>(_vertices) : _geometry.get();
}

PhMesh3dResource::View PhMesh3dResource::View::ofGpu(PhGpuBuffer &vertices,
                                                     PhGpuBuffer &indices,
                                                     PhGpuBuffer &arguments) {
  static const std::shared_ptr<Geometry> none = [] {
    auto empty = std::make_shared<Geometry>();
    empty->mesh = std::make_shared<PhMesh3d>();
    return empty;
  }();
  View view;
  view._geometry = none;
  view._vertices = &vertices;
  view._indices = &indices;
  view._arguments = &arguments;
  return view;
}

void PhMesh3dResource::View::draw(PhGpuCommandBuffer &commands,
                                  uint32_t indexCount, uint32_t instanceCount,
                                  uint32_t firstIndex,
                                  int32_t vertexOffset) const {
  if (_arguments)
    commands.drawIndexedIndirect(*_arguments);
  else
    commands.drawIndexed(indexCount, instanceCount, firstIndex, vertexOffset,
                         0);
}

PhMeshCut PhMesh3dResource::View::seen(const PhMatrix4f &transform,
                                       const PhViewOccluders *occluders) const {
  return _geometry && _geometry->parts && !isGpuWritten()
             ? _geometry->parts->seen(transform, occluders)
             : PhMeshCut();
}

PhGpuBuffer *PhMesh3dResource::View::vertexBuffer() const {
  if (_vertices)
    return _vertices;
  if (!_geometry ||
      (_geometry->mesh->vertexData().empty() && !_geometry->gpuReady))
    return nullptr;
  _geometry->prepare();
  return _geometry->vertexBuffer.get();
}

PhGpuBuffer *PhMesh3dResource::View::indexBuffer() const {
  if (_indices)
    return _indices;
  if (!_geometry ||
      (_geometry->mesh->indexData().empty() && !_geometry->gpuReady))
    return nullptr;
  _geometry->prepare();
  return _geometry->indexBuffer.get();
}

PhGpuBuffer *PhMesh3dResource::View::secondTexCoordBuffer() const {
  if (!_geometry || !_geometry->mesh->hasSecondTexCoords())
    return nullptr;
  _geometry->prepare();
  return _geometry->secondTexCoordBuffer.get();
}

bool PhMesh3dResource::View::isGpuReady() const {
  return _arguments || (_geometry && _geometry->gpuReady);
}

bool PhMesh3dResource::View::isGpuWritten() const {
  return _arguments || (_geometry && _geometry->gpuWritable);
}

PhMesh3dResource::PhMesh3dResource() : _impl(std::make_unique<Impl>()) {
  setMesh(nullptr);
}

PhMesh3dResource::PhMesh3dResource(std::shared_ptr<PhMesh3d> mesh)
    : PhMesh3dResource() {
  setMesh(std::move(mesh));
}

PhMesh3dResource::~PhMesh3dResource() = default;

void PhMesh3dResource::setMesh(std::shared_ptr<PhMesh3d> mesh) {
  auto next = std::make_shared<Geometry>();
  next->mesh = mesh ? std::move(mesh) : std::make_shared<PhMesh3d>();
  next->gpuWritable = _impl->gpuWritable;
  setGeometry(std::move(next));
}

void PhMesh3dResource::setGeometry(std::shared_ptr<Geometry> geometry) {
  _impl->fromOwner = false;
  _impl->released = false;
  {
    const std::lock_guard lock(_impl->mutex);
    // What a draw has in hand stays whole: it holds the one before.
    _impl->current = std::move(geometry);
  }
  markDirty();
  // The data changed, which is what a version is for. Bumping it here rather
  // than when the buffers are uploaded is what lets anything caching against
  // the geometry -- the shadow and occlusion maps -- settle on the first frame
  // instead of being invalidated by the upload it just triggered.
  incrementVersion();
  notifyPropertyChanged("vertexCount");
}

PhMesh3dResource::View PhMesh3dResource::view() const {
  View taken;
  taken._geometry = _impl->geometry();
  return taken;
}

PhMesh3dResource::View PhMesh3dResource::viewSeen(const PhMatrix4f &transform,
                                                  float width, float height,
                                                  float pixels) const {
  View whole = view();
  const std::shared_ptr<Geometry> geometry = whole._geometry;
  if (!(pixels > 0.0f) || !_impl->fromOwner || !geometry->mayHaveLevels())
    return whole;
  const PhAABB &bounds = geometry->mesh->localBounds();
  if (!bounds.isValid())
    return whole;
  // As large as it gets anywhere in it: across the picture by the longer way,
  // where it is nearest.
  const PhVector3f center = (bounds.min + bounds.max) * 0.5f;
  const PhVector3f half = (bounds.max - bounds.min) * 0.5f;
  const PhVector3f x(transform(0, 0), transform(0, 1), transform(0, 2));
  const PhVector3f y(transform(1, 0), transform(1, 1), transform(1, 2));
  const PhVector3f w(transform(3, 0), transform(3, 1), transform(3, 2));
  const float nearest = w.dot(center) + transform(3, 3) -
                        std::abs(w.x()) * half.x() -
                        std::abs(w.y()) * half.y() - std::abs(w.z()) * half.z();
  const float across = std::max(x.length() * width, y.length() * height) * 0.5f;
  if (!(nearest > 0.0f) || !(across > 0.0f))
    return whole;
  const float error = pixels * nearest / across;

  if (!geometry->hasLevels) {
    // Not for one whose triangles are still some pixels each.
    const float size = 2.0f * half.length() / (nearest / across);
    if (geometry->mesh->indexCount() / 3 > size * size / 8.0f)
      Geometry::makeLevels(geometry);
    return whole;
  }
  for (const auto &level : geometry->levels)
    if (level.error <= error)
      whole._geometry = level.geometry;
  return whole;
}

PhMeshRayHit PhMesh3dResource::raycast(const PhVector3f &origin,
                                       const PhVector3f &direction,
                                       float farthest) const {
  const auto geometry = _impl->geometry();
  const PhMesh3d &mesh = *geometry->mesh;
  const PhMeshRays *rays = geometry->raysFor(_impl->fromOwner);
  return rays ? rays->nearest(mesh, origin, direction, farthest)
              : PhMeshRays::nearestOfAll(mesh, origin, direction, farthest);
}

std::shared_ptr<PhMesh3d> PhMesh3dResource::mesh() const {
  return _impl->geometry()->mesh;
}

const PhByteArray &PhMesh3dResource::vertexData() const {
  return _impl->current->mesh->vertexData();
}

const PhByteArray &PhMesh3dResource::indexData() const {
  return _impl->current->mesh->indexData();
}

uint32_t PhMesh3dResource::vertexCount() const {
  return _impl->geometry()->mesh->vertexCount();
}

uint32_t PhMesh3dResource::indexCount() const {
  return _impl->geometry()->mesh->indexCount();
}

PhMesh3dResource::Topology PhMesh3dResource::topology() const {
  return _impl->geometry()->mesh->topology();
}

const std::vector<PhMesh3dResource::PhSubMesh3d> &
PhMesh3dResource::subMeshes() const {
  return _impl->current->mesh->subMeshes();
}

const PhAABB &PhMesh3dResource::localBounds() const {
  return _impl->bounds ? *_impl->bounds : _impl->current->mesh->localBounds();
}

void PhMesh3dResource::setLocalBounds(const PhAABB &bounds) {
  _impl->bounds = bounds;
  noteChange();
}

void PhMesh3dResource::setGpuWritable(bool writable) {
  const std::lock_guard lock(_impl->mutex);
  _impl->gpuWritable = writable;
  if (_impl->current->gpuWritable == writable)
    return;
  // Its own from here on: what writes to it is not to write to all that share.
  auto own = std::make_shared<Geometry>();
  own->mesh = _impl->current->mesh;
  own->gpuWritable = writable;
  _impl->current = std::move(own);
}

void PhMesh3dResource::prepareGpuResources() {
  if (_impl->geometry()->prepare())
    clearDirty();
}

PhGpuBuffer *PhMesh3dResource::vertexBuffer() const {
  return view().vertexBuffer();
}

PhGpuBuffer *PhMesh3dResource::indexBuffer() const {
  return view().indexBuffer();
}

bool PhMesh3dResource::isGpuReady() const { return view().isGpuReady(); }

void PhMesh3dResource::setMeshFromOwner(std::shared_ptr<PhMesh3d> mesh) {
  auto next = std::make_shared<Geometry>();
  next->mesh = mesh ? std::move(mesh) : std::make_shared<PhMesh3d>();
  next->gpuWritable = _impl->gpuWritable;
  next->parts = PhMeshCutter::of(*next->mesh);
  next->readLevels();
  setGeometry(std::move(next));
  _impl->fromOwner = true;
}

void PhMesh3dResource::shareMeshFromOwner(const PhMesh3dResource &same) {
  auto geometry = same._impl->geometry();
  if (geometry->gpuWritable || _impl->gpuWritable) {
    setMeshFromOwner(geometry->mesh);
    return;
  }
  // Worked out on the first ask, and from now on several may.
  geometry->mesh->localBounds();
  setGeometry(std::move(geometry));
  _impl->fromOwner = true;
}

bool PhMesh3dResource::needsOwnerContent() const {
  return _impl->fromOwner && _impl->released;
}

size_t PhMesh3dResource::contentBytes() const {
  const auto geometry = _impl->geometry();
  if (!geometry || !geometry->mesh)
    return 0;
  // Its part of what it shares; the one more is the one asked here.
  return geometry->bytes() / std::max<long>(geometry.use_count() - 1, 1);
}

bool PhMesh3dResource::canReleaseContent() const {
  return _impl->fromOwner && !_impl->released;
}

bool PhMesh3dResource::loadsInBackground() const { return _impl->fromOwner; }

void PhMesh3dResource::onLoad() {
  if (!needsOwnerContent())
    return;
  if (auto owner = PhResourceContainer::ownerOf(*this))
    owner->refillContent();
}

void PhMesh3dResource::onUnload() {
  if (!_impl->fromOwner)
    return;
  // An empty geometry in its place; a draw holding the one before keeps it.
  auto empty = std::make_shared<Geometry>();
  empty->mesh = std::make_shared<PhMesh3d>();
  {
    const std::lock_guard lock(_impl->mutex);
    empty->gpuWritable = _impl->gpuWritable;
    _impl->current = std::move(empty);
  }
  _impl->released = true;
}

void PhMesh3dResource::onEnable() {
  if (isDirty() && !vertexData().empty())
    prepareGpuResources();
}

void PhMesh3dResource::onDisable() {}

PhMeshProjection::Result
PhMesh3dResource::project(const PhMeshProjection::View &view,
                          const std::vector<PhVector2f> &probes) const {
  PhMeshProjection projection;
  if (!projection.render(*mesh(), view))
    throw std::runtime_error("nothing to draw: the mesh has no triangles in "
                             "that region, or the view has no direction");
  return projection.result(probes);
}

PH_REGISTRATION {
  PhType<PhMesh3dResource>("Mesh3dResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::AssetKind, "mesh3d")
      .typeMeta(PhMeta::AssetPreview, "mesh")
      .typeMeta(PhMeta::AssetIcon, "vector-triangle")
      .typeMeta(PhMeta::AssetColor, "#7aa2f7")
      .constructor<>()
      .base<PhResource>()
      .method("prepareGpuResources", &PhMesh3dResource::prepareGpuResources)
      .method("project", &PhMesh3dResource::project)
      .meta(PhMeta::ReadOnly)
      .params({"view", "probes"})
      .defaults({PhVariant(std::make_shared<PhMeshProjection::View>()),
                 PhVariant(std::make_shared<std::vector<PhVector2f>>())})
      .meta(PhMeta::Description,
            "Draw the mesh orthographically in its local coordinates, to find "
            "features that have no name (a lens, a hole). view: { direction "
            "(default {0,0,-1}: looking at the +Z side; {0,-1,0} looks down), "
            "up?, region?: {min, max} to zoom in or cut a section, size? "
            "(longest side px, default 768), shading?: Shaded|Depth|Normal, "
            "grid? (a line every tenth) }. probes: [{x, y}, ...] pixels to "
            "turn into the surface point under them. Returns the image and "
            "the exact mapping: local = origin + x*right + y*down (+ depth*"
            "forward) for pixel x, y. A model's meshes are in its resources.")
      .readOnlyProperty("vertexCount", &PhMesh3dResource::vertexCount)
      .readOnlyProperty("indexCount", &PhMesh3dResource::indexCount)
      .readOnlyProperty("isGpuReady", &PhMesh3dResource::isGpuReady)
      // Geometry in the mesh's local coordinates (meters).
      .readOnlyProperty("bounds",
                        [](const PhMesh3dResource &resource) {
                          const auto &mesh = resource.mesh();
                          return mesh ? mesh->localBounds() : PhAABB{};
                        })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("topology",
                        [](const PhMesh3dResource &resource) {
                          const auto &mesh = resource.mesh();
                          return mesh ? mesh->topology()
                                      : PhMesh3d::Topology::Triangles;
                        })
      .meta(PhMeta::Transient)
      .readOnlyProperty(
          "primitiveCount",
          [](const PhMesh3dResource &resource) -> uint32_t {
            const auto &mesh = resource.mesh();
            if (!mesh)
              return 0;
            const uint32_t count =
                mesh->indexCount() ? mesh->indexCount() : mesh->vertexCount();
            return count /
                   (mesh->topology() == PhMesh3d::Topology::Lines ? 2 : 3);
          })
      .meta(PhMeta::Transient);
}
