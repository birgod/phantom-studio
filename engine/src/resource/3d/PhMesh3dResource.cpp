#include "resource/3d/PhMesh3dResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "codec/3d/PhMeshLevelStore.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshLevels.hpp"
#include "core/PhMeshRays.hpp"
#include "core/PhViewOccluders.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "math/PhAABB.hpp"
#include "math/PhViewSides.hpp"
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
  std::shared_ptr<PhGpuBuffer> vertexBuffer;
  PhMeshVertexLayout vertexLayout = PhMeshVertexLayout::Full;
  std::shared_ptr<PhGpuBuffer> indexBuffer;
  std::shared_ptr<PhGpuBuffer> secondTexCoordBuffer;
  std::atomic<bool> gpuReady{false};

  // Coarser ones to be drawn in its place, the finest first; there once
  // `hasLevels` says so.
  struct Level {
    std::shared_ptr<Geometry> geometry;
    float error = 0.0f;
    float edge = 0.0f;
  };
  std::vector<Level> levels;
  // How long its edges are on the whole; there with the levels, which have
  // theirs.
  float edge = 0.0f;
  // Of a large one: its own triangles sorted by place, on its own vertices,
  // where each place is, and how many of the levels, from the first, have them
  // too.
  std::shared_ptr<Geometry> sorted;
  std::vector<PhAABB> places;
  size_t placed = 0;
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
    if (hasLevels) {
      for (const Level &level : levels)
        sum += level.geometry->bytes();
      if (sorted)
        sum += sorted->bytes();
    }
    return sum;
  }

  // Made on first ask, on the thread that asks (small, and a View keeps them).
  bool prepare() {
    if (gpuReady)
      return true;
    const std::lock_guard lock(gpuMutex);
    if (gpuReady)
      return true;
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device() || !makeVertices(*gs->device()) ||
        !makeIndices(*gs->device()))
      return false;
    gpuReady = true;
    if (isLevel && mesh->indexCount() > kMostOccluding * 3) {
      mesh->setVertexData({}, mesh->vertexCount());
      mesh->setIndexData({}, mesh->indexCount());
    }
    return true;
  }

  // The same, of one that has only indices, on `other`'s vertices. ⚠️ `other`
  // gets no indices by it: where that one is not drawn itself, it needs none.
  bool prepareOn(Geometry &other) {
    if (gpuReady)
      return true;
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device())
      return false;
    {
      const std::scoped_lock lock(gpuMutex, other.gpuMutex);
      if (!other.makeVertices(*gs->device()))
        return false;
      vertexBuffer = other.vertexBuffer;
      vertexLayout = other.vertexLayout;
      secondTexCoordBuffer = other.secondTexCoordBuffer;
    }
    return prepare();
  }

  // With the lock.
  bool makeVertices(PhGpuDevice &device) {
    const PhByteArray &vertexData = mesh->vertexData();
    if (!vertexData.empty() && !vertexBuffer) {
      // What writes them writes them in full.
      const auto packed =
          gpuWritable ? std::nullopt : phPackMeshVertices(*mesh);
      const PhByteArray &uploaded = packed ? *packed : vertexData;
      auto buffer = device.newBuffer();
      buffer->setType(PhGpuBufferType::Vertex);
      buffer->setUsage(PhGpuBufferUsage::Static);
      buffer->setComputeWritable(gpuWritable);
      buffer->setComputeReadable(true);
      buffer->setSize(uploaded.size());
      if (!buffer->create())
        return false;
      buffer->update(uploaded, 0);
      vertexBuffer = std::move(buffer);
      vertexLayout =
          packed ? PhMeshVertexLayout::Packed : PhMeshVertexLayout::Full;
    }

    if (mesh->hasSecondTexCoords() && !secondTexCoordBuffer) {
      const auto &all = mesh->secondTexCoords();
      const PhByteArray data(reinterpret_cast<const uint8_t *>(all.data()),
                             all.size() * sizeof(all[0]));
      auto buffer = device.newBuffer();
      buffer->setType(PhGpuBufferType::Vertex);
      buffer->setUsage(PhGpuBufferUsage::Static);
      buffer->setSize(data.size());
      if (!buffer->create())
        return false;
      buffer->update(data, 0);
      secondTexCoordBuffer = std::move(buffer);
    }
    return true;
  }
  bool makeIndices(PhGpuDevice &device) {
    const PhByteArray &indexData = mesh->indexData();
    if (!indexData.empty() && !indexBuffer) {
      auto buffer = device.newBuffer();
      buffer->setType(PhGpuBufferType::Index);
      buffer->setUsage(PhGpuBufferUsage::Static);
      buffer->setSize(indexData.size());
      if (!buffer->create())
        return false;
      buffer->update(indexData, 0);
      indexBuffer = std::move(buffer);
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
      const bool isSorted = own->mesh->vertexData().empty();
      if (level.regions.empty()) {
        own->parts = PhMeshCutter::of(*own->mesh);
      } else {
        own->parts = PhMeshCutter::ofPlaces(
            *own->mesh, (isSorted ? mesh : own->mesh)->vertices(),
            level.regions);
        if (own->parts)
          own->parts->growPlaces(places);
      }
      if (isSorted) {
        sorted = std::move(own);
        continue;
      }
      if (!level.regions.empty())
        placed = levels.size() + 1;
      levels.push_back({std::move(own), level.error});
    }
    // One level is for all of it.
    if (placed == 0)
      sorted.reset();
    measureEdges();
    hasLevels = true;
  }

  // Of all its triangles together.
  static float areaOf(const PhMesh3d &mesh) {
    const std::span<const PhMesh3d::Vertex> vertices = mesh.vertices();
    const std::span<const uint32_t> indices(
        reinterpret_cast<const uint32_t *>(mesh.indexData().data()),
        mesh.indexData().size() / sizeof(uint32_t));
    double area = 0.0;
    const auto add = [&](size_t first, size_t count, int64_t offset) {
      const size_t end = std::min(first + count, indices.size());
      const auto at = [&](size_t i) {
        const auto vertex = static_cast<size_t>(indices[i] + offset);
        return vertex < vertices.size() ? vertices[vertex].position
                                        : PhVector3f::Zero();
      };
      for (size_t i = first; i + 2 < end; i += 3)
        area += (at(i + 1) - at(i)).cross(at(i + 2) - at(i)).length() * 0.5;
    };
    for (const auto &part : mesh.subMeshes())
      add(part.firstIndex, part.indexCount, part.vertexOffset);
    if (mesh.subMeshes().empty())
      add(0, indices.size(), 0);
    return static_cast<float>(area);
  }

  // As if all were alike, for which the surface of the coarsest will do: it is
  // that of all of them, near enough.
  void measureEdges() {
    if (levels.empty())
      return;
    const float area = areaOf(*levels.back().geometry->mesh);
    const auto edgeOf = [&](const PhMesh3d &of) {
      const float triangles = static_cast<float>(of.indexCount()) / 3.0f;
      constexpr float kOfEqualSides = 0.4330127f;
      return triangles > 0.0f ? std::sqrt(area / (triangles * kOfEqualSides))
                              : 0.0f;
    };
    edge = edgeOf(*mesh);
    for (Level &level : levels)
      level.edge = edgeOf(*level.geometry->mesh);
  }

  // The coarsest of the first `count` levels that is off by no more than that;
  // 0 for none, else one more than which. `forEdges`: the first of them, or
  // none, whose edges are that long.
  size_t levelFor(float error, size_t count, bool forEdges) const {
    size_t found = 0;
    for (size_t i = 0; i < count; ++i) {
      if (forEdges && (found > 0 ? levels[found - 1].edge : edge) >= error)
        break;
      if (levels[i].error <= error)
        found = i + 1;
    }
    return found;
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

namespace {

// How much a thing may be off by, in its own units, to be off by no more than
// `pixels` of a picture that big, by `transform`.
class Allowed {
public:
  Allowed(const PhMatrix4f &transform, float width, float height, float pixels)
      : _ahead(transform(3, 0), transform(3, 1), transform(3, 2)),
        _offset(transform(3, 3)) {
    // Across the picture by the longer way.
    const PhVector3f x(transform(0, 0), transform(0, 1), transform(0, 2));
    const PhVector3f y(transform(1, 0), transform(1, 1), transform(1, 2));
    const float across =
        std::max(x.length() * width, y.length() * height) * 0.5f;
    _scale = across > 0.0f && pixels > 0.0f ? pixels / across : 0.0f;
  }

  // Anywhere in `box`, which is as where it is nearest; 0 where it reaches
  // behind the eye.
  float in(const PhAABB &box) const {
    const PhVector3f center = (box.min + box.max) * 0.5f;
    const PhVector3f half = (box.max - box.min) * 0.5f;
    const float nearest =
        _ahead.dot(center) + _offset - std::abs(_ahead.x()) * half.x() -
        std::abs(_ahead.y()) * half.y() - std::abs(_ahead.z()) * half.z();
    return nearest > 0.0f ? nearest * _scale : 0.0f;
  }

private:
  PhVector3f _ahead;
  float _offset = 0.0f;
  float _scale = 0.0f;
};

} // namespace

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

PhMeshVertexLayout PhMesh3dResource::View::vertexLayout() const {
  return !_vertices && vertexBuffer() ? _geometry->vertexLayout
                                      : PhMeshVertexLayout::Full;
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
  if (!_geometry)
    return nullptr;
  if (_geometry->mesh->hasSecondTexCoords())
    _geometry->prepare();
  else if (!_geometry->gpuReady)
    return nullptr;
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
                                                  float pixels,
                                                  bool forEdges) const {
  View whole = view();
  const std::shared_ptr<Geometry> geometry = whole._geometry;
  if (!(pixels > 0.0f) || !_impl->fromOwner || !geometry->mayHaveLevels())
    return whole;
  const PhAABB &bounds = geometry->mesh->localBounds();
  if (!bounds.isValid())
    return whole;
  const float error = Allowed(transform, width, height, pixels).in(bounds);
  if (!geometry->hasLevels) {
    // Not for one whose triangles are still some pixels each, unless some of it
    // may be far away though it is near.
    const float triangles =
        static_cast<float>(geometry->mesh->indexCount()) / 3;
    const float size = (bounds.max - bounds.min).length() * pixels / error;
    if (triangles >= PhPlacedMeshTriangles || triangles > size * size / 8.0f)
      Geometry::makeLevels(geometry);
    return whole;
  }
  if (const size_t level =
          geometry->levelFor(error, geometry->levels.size(), forEdges))
    whole._geometry = geometry->levels[level - 1].geometry;
  return whole;
}

PhMesh3dResource::Pieces PhMesh3dResource::piecesSeen(
    const PhMatrix4f &transform, float width, float height, float pixels,
    const PhViewOccluders *occluders, bool forEdges) const {
  const std::shared_ptr<Geometry> geometry = _impl->geometry();
  View whole = viewSeen(transform, width, height, pixels, forEdges);
  // Which level that is: past those with places, or so coarse that it hides
  // others (kMostOccluding) and is to be the same as there, it is for all.
  const auto isPlaced = [&] {
    if (!(pixels > 0.0f) || !geometry->hasLevels || !geometry->sorted)
      return false;
    if (whole._geometry == geometry)
      return true;
    if (whole.mesh().indexCount() <= kMostOccluding * 3)
      return false;
    for (size_t i = 0; i < geometry->placed; ++i)
      if (whole._geometry == geometry->levels[i].geometry)
        return true;
    return false;
  };
  if (!isPlaced()) {
    PhMeshCut cut = whole.seen(transform, occluders);
    return {{std::move(whole), std::move(cut)}, {}};
  }

  constexpr uint8_t kNone = 0xff;
  const PhViewSides sides(transform);
  const Allowed allowed(transform, width, height, pixels);
  if (occluders && occluders->isEmpty())
    occluders = nullptr;
  thread_local std::vector<uint8_t> levels;
  levels.assign(geometry->places.size(), kNone);
  uint8_t finest = kNone, coarsest = 0;
  for (size_t i = 0; i < levels.size(); ++i) {
    const PhAABB &box = geometry->places[i];
    if (!sides.mayShow(box) ||
        (occluders && occluders->isBehind(box, transform)))
      continue;
    levels[i] = static_cast<uint8_t>(
        geometry->levelFor(allowed.in(box), geometry->placed, forEdges));
    finest = std::min(finest, levels[i]);
    coarsest = std::max(coarsest, levels[i]);
  }
  Pieces pieces{{std::move(whole), PhMeshCut::nothing()}, {}};
  // The furthest first, which are the coarsest: what is seen through is drawn
  // over what was there before.
  for (size_t level = coarsest + size_t{1}; level-- > finest;) {
    View view;
    view._geometry =
        level > 0 ? geometry->levels[level - 1].geometry : geometry->sorted;
    if (level == 0)
      geometry->sorted->prepareOn(*geometry);
    const PhMeshCutter *const parts = view._geometry->parts.get();
    if (!parts)
      continue;
    PhMeshCut cut = finest == coarsest
                        ? parts->seen(transform, occluders)
                        : parts->seen(transform, occluders, levels,
                                      static_cast<uint8_t>(level));
    if (cut.isNothing())
      continue;
    if (pieces.isNothing())
      pieces.first = {std::move(view), std::move(cut)};
    else
      pieces.others.push_back({std::move(view), std::move(cut)});
  }
  return pieces;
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

bool PhMesh3dResource::moveVertices(std::shared_ptr<PhMesh3d> mesh) {
  const std::shared_ptr<Geometry> before = _impl->geometry();
  if (!mesh || !before->gpuWritable || !before->gpuReady ||
      !before->vertexBuffer ||
      before->vertexBuffer->size() != mesh->vertexData().size() ||
      before->mesh->indexCount() != mesh->indexCount())
    return false;
  auto next = std::make_shared<Geometry>();
  next->mesh = std::move(mesh);
  next->gpuWritable = true;
  next->vertexBuffer = before->vertexBuffer;
  next->vertexLayout = before->vertexLayout;
  next->indexBuffer = before->indexBuffer;
  next->secondTexCoordBuffer = before->secondTexCoordBuffer;
  next->gpuReady = true;
  {
    const std::lock_guard lock(_impl->mutex);
    _impl->current = std::move(next);
  }
  incrementVersion();
  return true;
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
