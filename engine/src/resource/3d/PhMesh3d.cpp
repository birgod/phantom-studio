#include "PhMesh3d.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"
#include <iostream>
#include <mutex>

struct PhMesh3d::Impl {
  PhByteArray vertexData;
  PhByteArray indexData;
  uint32_t vertexCount = 0;
  uint32_t indexCount = 0;

  std::unique_ptr<PhGpuBuffer> vertexBuffer;
  std::unique_ptr<PhGpuBuffer> indexBuffer;
  bool gpuReady = false;

  // Protects GPU resource creation when multiple scenes access concurrently
  mutable std::mutex gpuMutex;
};

PhMesh3d::PhMesh3d() : _impl(std::make_unique<Impl>()) {}

PhMesh3d::~PhMesh3d() {
  if (_impl->vertexBuffer) {
    _impl->vertexBuffer->destroy();
  }
  if (_impl->indexBuffer) {
    _impl->indexBuffer->destroy();
  }
}

void PhMesh3d::setVertexData(const PhByteArray &data, uint32_t count) {
  _impl->vertexData = data;
  _impl->vertexCount = count;
  _impl->gpuReady = false;
  markDirty();
}

void PhMesh3d::setIndexData(const PhByteArray &data, uint32_t count) {
  _impl->indexData = data;
  _impl->indexCount = count;
  _impl->gpuReady = false;
  markDirty();
}

const PhByteArray &PhMesh3d::getVertexData() const {
  return _impl->vertexData;
}

const PhByteArray &PhMesh3d::getIndexData() const { return _impl->indexData; }

uint32_t PhMesh3d::getVertexCount() const { return _impl->vertexCount; }

uint32_t PhMesh3d::getIndexCount() const { return _impl->indexCount; }

void PhMesh3d::prepareGpuResources() {
  std::lock_guard lock(_impl->gpuMutex);
  if (_impl->gpuReady) {
    return;
  }

  auto *engine = &PhEngine::getInstance();
  auto *gs = engine->getServer<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) {
    std::cerr << "Error: Graphics server not available" << std::endl;
    return;
  }

  auto *device = gs->getDevice();

  // Create vertex buffer
  if (!_impl->vertexData.empty() && !_impl->vertexBuffer) {
    _impl->vertexBuffer = device->newBuffer();
    _impl->vertexBuffer->setType(PhGpuBufferType::Vertex);
    _impl->vertexBuffer->setUsage(PhGpuBufferUsage::Static);
    _impl->vertexBuffer->setSize(_impl->vertexData.size());

    if (_impl->vertexBuffer->create()) {
      _impl->vertexBuffer->update(_impl->vertexData, 0);
    } else {
      std::cerr << "Error: Failed to create vertex buffer" << std::endl;
      return;
    }
  }

  // Create index buffer
  if (!_impl->indexData.empty() && !_impl->indexBuffer) {
    _impl->indexBuffer = device->newBuffer();
    _impl->indexBuffer->setType(PhGpuBufferType::Index);
    _impl->indexBuffer->setUsage(PhGpuBufferUsage::Static);
    _impl->indexBuffer->setSize(_impl->indexData.size());

    if (_impl->indexBuffer->create()) {
      _impl->indexBuffer->update(_impl->indexData, 0);
    } else {
      std::cerr << "Error: Failed to create index buffer" << std::endl;
      return;
    }
  }

  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();

  std::cout << "PhMesh3d: GPU resources prepared (" << _impl->vertexCount
            << " vertices, " << _impl->indexCount << " indices)" << std::endl;
}

PhGpuBuffer *PhMesh3d::getVertexBuffer() const {
  if (!_impl->gpuReady && !_impl->vertexData.empty())
    const_cast<PhMesh3d *>(this)->prepareGpuResources();
  return _impl->vertexBuffer.get();
}

PhGpuBuffer *PhMesh3d::getIndexBuffer() const {
  if (!_impl->gpuReady && !_impl->indexData.empty())
    const_cast<PhMesh3d *>(this)->prepareGpuResources();
  return _impl->indexBuffer.get();
}

bool PhMesh3d::isGpuReady() const { return _impl->gpuReady; }

void PhMesh3d::enabled() {
  // Called when resource is enabled
  if (isDirty() && !_impl->vertexData.empty()) {
    prepareGpuResources();
  }
}

void PhMesh3d::disabled() {
  // Called when resource is disabled
  // GPU resources are kept alive, just mark for potential cleanup
}

PH_REGISTRATION {
  PhType<PhMesh3d>("PhMesh3d")
      .constructor<>()
      .base_class<PhResource>()
      .method("setVertexData", &PhMesh3d::setVertexData)
      .method("setIndexData", &PhMesh3d::setIndexData)
      .method("prepareGpuResources", &PhMesh3d::prepareGpuResources)
      .readonly_property("vertexCount", &PhMesh3d::getVertexCount)
      .readonly_property("indexCount", &PhMesh3d::getIndexCount)
      .readonly_property("isGpuReady", &PhMesh3d::isGpuReady);
}
