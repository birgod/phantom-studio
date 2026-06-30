#include "PhMesh3dResource.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <mutex>

struct PhMesh3dResource::Impl {
  PhByteArray vertexData;
  PhByteArray indexData;
  uint32_t vertexCount = 0;
  uint32_t indexCount = 0;

  std::vector<PhMesh3dResource::PhSubMesh3d> subMeshes;

  std::unique_ptr<PhGpuBuffer> vertexBuffer;
  std::unique_ptr<PhGpuBuffer> indexBuffer;
  bool gpuReady = false;

  mutable PhAABB localBounds;
  mutable bool localBoundsValid = false;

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

void PhMesh3dResource::setVertexData(const PhByteArray &data, uint32_t count) {
  _impl->vertexData = data;
  _impl->vertexCount = count;
  _impl->gpuReady = false;
  _impl->localBoundsValid = false;
  markDirty();
}

const PhAABB &PhMesh3dResource::getLocalBounds() const {
  if (!_impl->localBoundsValid) {
    _impl->localBounds = PhAABB{};
    const uint8_t *bytes = _impl->vertexData.data();
    const size_t stride = sizeof(Vertex);
    if (bytes && _impl->vertexData.size() >= stride) {
      const uint32_t count = std::min<uint32_t>(
          _impl->vertexCount,
          static_cast<uint32_t>(_impl->vertexData.size() / stride));
      for (uint32_t i = 0; i < count; ++i)
        _impl->localBounds.expand(
            reinterpret_cast<const Vertex *>(bytes + i * stride)->position);
    }
    _impl->localBoundsValid = true;
  }
  return _impl->localBounds;
}

void PhMesh3dResource::setIndexData(const PhByteArray &data, uint32_t count) {
  _impl->indexData = data;
  _impl->indexCount = count;
  _impl->gpuReady = false;
  markDirty();
}

const PhByteArray &PhMesh3dResource::getVertexData() const {
  return _impl->vertexData;
}

const PhByteArray &PhMesh3dResource::getIndexData() const {
  return _impl->indexData;
}

uint32_t PhMesh3dResource::getVertexCount() const { return _impl->vertexCount; }

uint32_t PhMesh3dResource::getIndexCount() const { return _impl->indexCount; }

void PhMesh3dResource::prepareGpuResources() {
  std::lock_guard lock(_impl->gpuMutex);
  if (_impl->gpuReady)
    return;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;

  auto *device = gs->getDevice();

  if (!_impl->vertexData.empty() && !_impl->vertexBuffer) {
    _impl->vertexBuffer = device->newBuffer();
    _impl->vertexBuffer->setType(PhGpuBufferType::Vertex);
    _impl->vertexBuffer->setUsage(PhGpuBufferUsage::Static);
    _impl->vertexBuffer->setSize(_impl->vertexData.size());

    if (_impl->vertexBuffer->create()) {
      _impl->vertexBuffer->update(_impl->vertexData, 0);
    } else {
      return;
    }
  }

  if (!_impl->indexData.empty() && !_impl->indexBuffer) {
    _impl->indexBuffer = device->newBuffer();
    _impl->indexBuffer->setType(PhGpuBufferType::Index);
    _impl->indexBuffer->setUsage(PhGpuBufferUsage::Static);
    _impl->indexBuffer->setSize(_impl->indexData.size());

    if (_impl->indexBuffer->create()) {
      _impl->indexBuffer->update(_impl->indexData, 0);
    } else {
      return;
    }
  }

  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
}

PhGpuBuffer *PhMesh3dResource::getVertexBuffer() const {
  if (!_impl->gpuReady && !_impl->vertexData.empty())
    const_cast<PhMesh3dResource *>(this)->prepareGpuResources();
  return _impl->vertexBuffer.get();
}

PhGpuBuffer *PhMesh3dResource::getIndexBuffer() const {
  if (!_impl->gpuReady && !_impl->indexData.empty())
    const_cast<PhMesh3dResource *>(this)->prepareGpuResources();
  return _impl->indexBuffer.get();
}

bool PhMesh3dResource::isGpuReady() const { return _impl->gpuReady; }

void PhMesh3dResource::addSubMesh(PhSubMesh3d subMesh) {
  _impl->subMeshes.push_back(subMesh);
}

const std::vector<PhMesh3dResource::PhSubMesh3d> &
PhMesh3dResource::getSubMeshes() const {
  return _impl->subMeshes;
}

void PhMesh3dResource::clearSubMeshes() { _impl->subMeshes.clear(); }

void PhMesh3dResource::onEnable() {
  if (isDirty() && !_impl->vertexData.empty())
    prepareGpuResources();
}

void PhMesh3dResource::onDisable() {}

PH_REGISTRATION {
  PhType<PhMesh3dResource>("PhMesh3dResource")
      .constructor<>()
      .base_class<PhResource>()
      .method("setVertexData", &PhMesh3dResource::setVertexData)
      .method("setIndexData", &PhMesh3dResource::setIndexData)
      .method("prepareGpuResources", &PhMesh3dResource::prepareGpuResources)
      .readonly_property("vertexCount", &PhMesh3dResource::getVertexCount)
      .readonly_property("indexCount", &PhMesh3dResource::getIndexCount)
      .readonly_property("isGpuReady", &PhMesh3dResource::isGpuReady);
}
