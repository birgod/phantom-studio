#include "PhMesh3dResource.hpp"
#include "PhAABB.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhMesh3d.hpp"
#include "PhReflection.hpp"
#include <mutex>

struct PhMesh3dResource::Impl {
  std::shared_ptr<PhMesh3d> mesh = std::make_shared<PhMesh3d>();

  std::unique_ptr<PhGpuBuffer> vertexBuffer;
  std::unique_ptr<PhGpuBuffer> indexBuffer;
  bool gpuReady = false;

  // Protects GPU resource creation when multiple scenes access concurrently
  mutable std::mutex gpuMutex;
};

PhMesh3dResource::PhMesh3dResource() : _impl(std::make_unique<Impl>()) {}

PhMesh3dResource::~PhMesh3dResource() {
  if (_impl->vertexBuffer) {
    _impl->vertexBuffer->destroy();
  }
  if (_impl->indexBuffer) {
    _impl->indexBuffer->destroy();
  }
}

void PhMesh3dResource::setMesh(std::shared_ptr<PhMesh3d> mesh) {
  std::lock_guard lock(_impl->gpuMutex);
  _impl->mesh = mesh ? std::move(mesh) : std::make_shared<PhMesh3d>();
  if (_impl->vertexBuffer) {
    _impl->vertexBuffer->destroy();
    _impl->vertexBuffer.reset();
  }
  if (_impl->indexBuffer) {
    _impl->indexBuffer->destroy();
    _impl->indexBuffer.reset();
  }
  _impl->gpuReady = false;
  markDirty();
  // The data changed, which is what a version is for. Bumping it here rather
  // than when the buffers are uploaded is what lets anything caching against
  // the geometry -- the shadow and occlusion maps -- settle on the first frame
  // instead of being invalidated by the upload it just triggered.
  incrementVersion();
  notifyPropertyChanged("vertexCount");
}

const std::shared_ptr<PhMesh3d> &PhMesh3dResource::getMesh() const {
  return _impl->mesh;
}

const PhByteArray &PhMesh3dResource::getVertexData() const {
  return _impl->mesh->getVertexData();
}

const PhByteArray &PhMesh3dResource::getIndexData() const {
  return _impl->mesh->getIndexData();
}

uint32_t PhMesh3dResource::getVertexCount() const {
  return _impl->mesh->getVertexCount();
}

uint32_t PhMesh3dResource::getIndexCount() const {
  return _impl->mesh->getIndexCount();
}

PhMesh3dResource::Topology PhMesh3dResource::getTopology() const {
  return _impl->mesh->getTopology();
}

const std::vector<PhMesh3dResource::PhSubMesh3d> &
PhMesh3dResource::getSubMeshes() const {
  return _impl->mesh->getSubMeshes();
}

const PhAABB &PhMesh3dResource::getLocalBounds() const {
  return _impl->mesh->getLocalBounds();
}

void PhMesh3dResource::prepareGpuResources() {
  std::lock_guard lock(_impl->gpuMutex);
  if (_impl->gpuReady)
    return;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;

  auto *device = gs->getDevice();
  const PhByteArray &vertexData = _impl->mesh->getVertexData();
  const PhByteArray &indexData = _impl->mesh->getIndexData();

  if (!vertexData.empty() && !_impl->vertexBuffer) {
    _impl->vertexBuffer = device->newBuffer();
    _impl->vertexBuffer->setType(PhGpuBufferType::Vertex);
    _impl->vertexBuffer->setUsage(PhGpuBufferUsage::Static);
    _impl->vertexBuffer->setSize(vertexData.size());

    if (_impl->vertexBuffer->create()) {
      _impl->vertexBuffer->update(vertexData, 0);
    } else {
      return;
    }
  }

  if (!indexData.empty() && !_impl->indexBuffer) {
    _impl->indexBuffer = device->newBuffer();
    _impl->indexBuffer->setType(PhGpuBufferType::Index);
    _impl->indexBuffer->setUsage(PhGpuBufferUsage::Static);
    _impl->indexBuffer->setSize(indexData.size());

    if (_impl->indexBuffer->create()) {
      _impl->indexBuffer->update(indexData, 0);
    } else {
      return;
    }
  }

  _impl->gpuReady = true;
  clearDirty();
}

PhGpuBuffer *PhMesh3dResource::getVertexBuffer() const {
  if (!_impl->gpuReady && !_impl->mesh->getVertexData().empty())
    const_cast<PhMesh3dResource *>(this)->prepareGpuResources();
  return _impl->vertexBuffer.get();
}

PhGpuBuffer *PhMesh3dResource::getIndexBuffer() const {
  if (!_impl->gpuReady && !_impl->mesh->getIndexData().empty())
    const_cast<PhMesh3dResource *>(this)->prepareGpuResources();
  return _impl->indexBuffer.get();
}

bool PhMesh3dResource::isGpuReady() const { return _impl->gpuReady; }

void PhMesh3dResource::onEnable() {
  if (isDirty() && !_impl->mesh->getVertexData().empty())
    prepareGpuResources();
}

void PhMesh3dResource::onDisable() {}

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
