#include "PhPointCloudResource.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhReflection.hpp"
#include <cstring>
#include <mutex>

static_assert(sizeof(PhPointCloudResource::GpuPoint) == 32);

struct PhPointCloudResource::Impl {
  PhPointCloud pointCloud;
  PhByteArray gpuPointData;
  std::unique_ptr<PhGpuBuffer> pointBuffer;
  bool gpuReady = false;
  bool dynamic = false;
  mutable std::mutex gpuMutex;
};

PhPointCloudResource::PhPointCloudResource()
    : _impl(std::make_unique<Impl>()) {}

PhPointCloudResource::~PhPointCloudResource() {
  if (_impl->pointBuffer) {
    _impl->pointBuffer->destroy();
  }
}

void PhPointCloudResource::setPointCloud(PhPointCloud pointCloud) {
  std::lock_guard lock(_impl->gpuMutex);
  _impl->pointCloud = std::move(pointCloud);
  _impl->gpuPointData.clear();
  if (_impl->pointBuffer) {
    _impl->pointBuffer->destroy();
    _impl->pointBuffer.reset();
  }
  _impl->gpuReady = false;
  markDirty();
  notifyPropertyChanged("pointCount");
}

const PhPointCloud &PhPointCloudResource::getPointCloud() const {
  return _impl->pointCloud;
}

uint32_t PhPointCloudResource::getPointCount() const {
  return _impl->pointCloud.getPointCount();
}

const PhAABB &PhPointCloudResource::getLocalBounds() const {
  return _impl->pointCloud.getBounds();
}

void PhPointCloudResource::setDynamic(bool dynamic) {
  if (_impl->dynamic == dynamic) {
    return;
  }
  _impl->dynamic = dynamic;
  markDirty();
  notifyPropertyChanged("dynamic");
}

bool PhPointCloudResource::isDynamic() const { return _impl->dynamic; }

void PhPointCloudResource::prepareGpuResources() {
  std::lock_guard lock(_impl->gpuMutex);
  if (_impl->gpuReady) {
    return;
  }

  const uint32_t count = _impl->pointCloud.getPointCount();
  if (count == 0) {
    return;
  }

  PhByteArray gpuData(static_cast<size_t>(count) * sizeof(GpuPoint));
  auto *dst = reinterpret_cast<GpuPoint *>(gpuData.data());
  for (uint32_t i = 0; i < count; ++i) {
    PhVector3f position;
    if (!_impl->pointCloud.readPosition(i, position)) {
      continue;
    }
    dst[i].position = position;
    if (!_impl->pointCloud.readColor(i, dst[i].color)) {
      dst[i].color = PhColor::White;
    }
    if (!_impl->pointCloud.readIntensity(i, dst[i].intensity)) {
      dst[i].intensity = 0.0f;
    }
  }
  _impl->gpuPointData = std::move(gpuData);

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice()) {
    return;
  }

  auto *device = gs->getDevice();
  _impl->pointBuffer = device->newBuffer();
  _impl->pointBuffer->setType(PhGpuBufferType::Vertex);
  _impl->pointBuffer->setUsage(_impl->dynamic ? PhGpuBufferUsage::Dynamic
                                              : PhGpuBufferUsage::Static);
  _impl->pointBuffer->setSize(
      static_cast<uint32_t>(_impl->gpuPointData.size()));

  if (!_impl->pointBuffer->create()) {
    _impl->pointBuffer.reset();
    return;
  }
  if (!_impl->pointBuffer->update(_impl->gpuPointData, 0)) {
    _impl->pointBuffer->destroy();
    _impl->pointBuffer.reset();
    return;
  }

  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
}

PhGpuBuffer *PhPointCloudResource::getPointBuffer() const {
  if (!_impl->gpuReady && _impl->pointCloud.getPointCount() > 0) {
    const_cast<PhPointCloudResource *>(this)->prepareGpuResources();
  }
  return _impl->pointBuffer.get();
}

bool PhPointCloudResource::isGpuReady() const { return _impl->gpuReady; }

void PhPointCloudResource::onEnable() {
  if (isDirty() && _impl->pointCloud.getPointCount() > 0) {
    prepareGpuResources();
  }
}

void PhPointCloudResource::onDisable() {}

void PhPointCloudResource::onUnload() {
  std::lock_guard lock(_impl->gpuMutex);
  if (_impl->pointBuffer) {
    _impl->pointBuffer->destroy();
    _impl->pointBuffer.reset();
  }
  _impl->gpuReady = false;
  _impl->gpuPointData.clear();
}

PH_REGISTRATION {
  PhType<PhPointCloudResource>("PhPointCloudResource")
      .constructor<>()
      .base_class<PhResource>()
      .property("dynamic", &PhPointCloudResource::isDynamic,
                &PhPointCloudResource::setDynamic)
      .readonly_property("pointCount", &PhPointCloudResource::getPointCount)
      .readonly_property("isGpuReady", &PhPointCloudResource::isGpuReady)
      .method("prepareGpuResources",
              &PhPointCloudResource::prepareGpuResources);
}
