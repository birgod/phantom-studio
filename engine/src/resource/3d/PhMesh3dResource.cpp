#include "resource/3d/PhMesh3dResource.hpp"

#include "PhEngine.hpp"
#include "core/PhMesh3d.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "math/PhAABB.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceContainer.hpp"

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
  std::atomic<bool> gpuReady{false};

  ~Geometry() {
    if (vertexBuffer)
      vertexBuffer->destroy();
    if (indexBuffer)
      indexBuffer->destroy();
  }

  // Made on first ask, on the thread that asks (small, and a View keeps them).
  bool prepare() {
    if (gpuReady)
      return true;
    const std::lock_guard lock(gpuMutex);
    if (gpuReady)
      return true;
    auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->getDevice())
      return false;
    auto *device = gs->getDevice();
    const PhByteArray &vertexData = mesh->getVertexData();
    const PhByteArray &indexData = mesh->getIndexData();
    if (!vertexData.empty() && !vertexBuffer) {
      auto buffer = device->newBuffer();
      buffer->setType(PhGpuBufferType::Vertex);
      buffer->setUsage(PhGpuBufferUsage::Static);
      buffer->setComputeWritable(gpuWritable);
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

PhGpuBuffer *PhMesh3dResource::View::vertexBuffer() const {
  if (!_geometry || _geometry->mesh->getVertexData().empty())
    return nullptr;
  _geometry->prepare();
  return _geometry->vertexBuffer.get();
}

PhGpuBuffer *PhMesh3dResource::View::indexBuffer() const {
  if (!_geometry || _geometry->mesh->getIndexData().empty())
    return nullptr;
  _geometry->prepare();
  return _geometry->indexBuffer.get();
}

bool PhMesh3dResource::View::isGpuReady() const {
  return _geometry && _geometry->gpuReady;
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
  _impl->fromOwner = false;
  _impl->released = false;
  auto next = std::make_shared<Geometry>();
  next->mesh = mesh ? std::move(mesh) : std::make_shared<PhMesh3d>();
  {
    const std::lock_guard lock(_impl->mutex);
    next->gpuWritable = _impl->gpuWritable;
    // What a draw has in hand stays whole: it holds the one before.
    _impl->current = std::move(next);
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

std::shared_ptr<PhMesh3d> PhMesh3dResource::getMesh() const {
  return _impl->geometry()->mesh;
}

const PhByteArray &PhMesh3dResource::getVertexData() const {
  return _impl->current->mesh->getVertexData();
}

const PhByteArray &PhMesh3dResource::getIndexData() const {
  return _impl->current->mesh->getIndexData();
}

uint32_t PhMesh3dResource::getVertexCount() const {
  return _impl->geometry()->mesh->getVertexCount();
}

uint32_t PhMesh3dResource::getIndexCount() const {
  return _impl->geometry()->mesh->getIndexCount();
}

PhMesh3dResource::Topology PhMesh3dResource::getTopology() const {
  return _impl->geometry()->mesh->getTopology();
}

const std::vector<PhMesh3dResource::PhSubMesh3d> &
PhMesh3dResource::getSubMeshes() const {
  return _impl->current->mesh->getSubMeshes();
}

const PhAABB &PhMesh3dResource::getLocalBounds() const {
  return _impl->bounds ? *_impl->bounds
                       : _impl->current->mesh->getLocalBounds();
}

void PhMesh3dResource::setLocalBounds(const PhAABB &bounds) {
  _impl->bounds = bounds;
}

void PhMesh3dResource::setGpuWritable(bool writable) {
  const std::lock_guard lock(_impl->mutex);
  _impl->gpuWritable = writable;
  _impl->current->gpuWritable = writable;
}

void PhMesh3dResource::prepareGpuResources() {
  if (_impl->geometry()->prepare())
    clearDirty();
}

PhGpuBuffer *PhMesh3dResource::getVertexBuffer() const {
  return view().vertexBuffer();
}

PhGpuBuffer *PhMesh3dResource::getIndexBuffer() const {
  return view().indexBuffer();
}

bool PhMesh3dResource::isGpuReady() const { return view().isGpuReady(); }

void PhMesh3dResource::setMeshFromOwner(std::shared_ptr<PhMesh3d> mesh) {
  setMesh(std::move(mesh));
  _impl->fromOwner = true;
}

bool PhMesh3dResource::needsOwnerContent() const {
  return _impl->fromOwner && _impl->released;
}

size_t PhMesh3dResource::contentBytes() const {
  const auto geometry = _impl->geometry();
  if (!geometry || !geometry->mesh)
    return 0;
  return geometry->mesh->getVertexData().size() +
         geometry->mesh->getIndexData().size();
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
  if (isDirty() && !getVertexData().empty())
    prepareGpuResources();
}

void PhMesh3dResource::onDisable() {}

PhMeshProjection::Result
PhMesh3dResource::project(const PhMeshProjection::View &view,
                          const std::vector<PhVector2f> &probes) const {
  PhMeshProjection projection;
  if (!projection.render(*getMesh(), view))
    throw std::runtime_error("nothing to draw: the mesh has no triangles in "
                             "that region, or the view has no direction");
  return projection.result(probes);
}

PH_REGISTRATION {
  PhType<PhMesh3dResource>("Mesh3dResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Geometry")
      .type_meta(PhMeta::AssetKind, "mesh3d")
      .type_meta(PhMeta::AssetPreview, "mesh")
      .type_meta(PhMeta::AssetIcon, "vector-triangle")
      .type_meta(PhMeta::AssetColor, "#7aa2f7")
      .constructor<>()
      .base_class<PhResource>()
      .method("prepareGpuResources", &PhMesh3dResource::prepareGpuResources)
      .method("project", &PhMesh3dResource::project)
      .meta(PhMeta::ReadOnly, true)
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
      .readonly_property("vertexCount", &PhMesh3dResource::getVertexCount)
      .readonly_property("indexCount", &PhMesh3dResource::getIndexCount)
      .readonly_property("isGpuReady", &PhMesh3dResource::isGpuReady)
      // Geometry in the mesh's local coordinates (meters).
      .readonly_property("bounds",
                         [](const PhMesh3dResource &resource) {
                           const auto &mesh = resource.getMesh();
                           return mesh ? mesh->getLocalBounds() : PhAABB{};
                         })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .readonly_property("topology",
                         [](const PhMesh3dResource &resource) {
                           const auto &mesh = resource.getMesh();
                           return static_cast<int>(
                               mesh ? mesh->getTopology()
                                    : PhMesh3d::Topology::Triangles);
                         })
      .meta(PhMeta::Enum, "MeshTopology")
      .meta(PhMeta::Transient, true)
      .readonly_property(
          "primitiveCount",
          [](const PhMesh3dResource &resource) -> uint32_t {
            const auto &mesh = resource.getMesh();
            if (!mesh)
              return 0;
            const uint32_t count = mesh->getIndexCount()
                                       ? mesh->getIndexCount()
                                       : mesh->getVertexCount();
            return count /
                   (mesh->getTopology() == PhMesh3d::Topology::Lines ? 2 : 3);
          })
      .meta(PhMeta::Transient, true);
}
