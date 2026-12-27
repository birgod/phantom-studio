#include "resource/3d/PhMesh3dResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhMesh3d.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "math/PhAABB.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceContainer.hpp"

#include <algorithm>
#include <atomic>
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
    return true;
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

PhGpuBuffer *PhMesh3dResource::View::vertexBuffer() const {
  if (_vertices)
    return _vertices;
  if (!_geometry || _geometry->mesh->vertexData().empty())
    return nullptr;
  _geometry->prepare();
  return _geometry->vertexBuffer.get();
}

PhGpuBuffer *PhMesh3dResource::View::indexBuffer() const {
  if (_indices)
    return _indices;
  if (!_geometry || _geometry->mesh->indexData().empty())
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
  setMesh(std::move(mesh));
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
  const size_t bytes =
      geometry->mesh->vertexData().size() + geometry->mesh->indexData().size() +
      geometry->mesh->secondTexCoords().size() * sizeof(PhVector2f);
  // Its part of what it shares; the one more is the one asked here.
  return bytes / std::max<long>(geometry.use_count() - 1, 1);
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
