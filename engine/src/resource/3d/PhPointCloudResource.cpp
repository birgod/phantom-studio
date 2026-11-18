#include "resource/3d/PhPointCloudResource.hpp"

#include "PhEngine.hpp"
#include "codec/PhCodecs.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <mutex>

static_assert(sizeof(PhPointCloudResource::GpuPoint) == 20);

namespace {

std::string extensionOf(const std::string &path) {
  std::filesystem::path fsPath(path);
  std::string ext = fsPath.extension().string();
  if (!ext.empty() && ext.front() == '.') {
    ext.erase(ext.begin());
  }
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return ext;
}

} // namespace

struct PhPointCloudResource::Impl {
  PhPointCloud pointCloud;
  std::string sourcePath;
  // The file last read: an edit reads again only when the path moved off it.
  std::string readPath;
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
  // A dynamic cloud is replaced every frame (a live sensor): its buffer is
  // kept and refilled while it is big enough, rather than a new GPU
  // allocation per frame.
  if (_impl->pointBuffer && !_impl->dynamic) {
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

void PhPointCloudResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened) {
    return;
  }
  _impl->sourcePath = shortened;
  {
    std::lock_guard lock(_impl->gpuMutex);
    _impl->pointCloud.clear();
    _impl->gpuPointData.clear();
    if (_impl->pointBuffer) {
      _impl->pointBuffer->destroy();
      _impl->pointBuffer.reset();
    }
    _impl->gpuReady = false;
  }
  markDirty();
  notifyPropertyChanged("sourcePath");
  notifyPropertyChanged("pointCount");
}

const std::string &PhPointCloudResource::getSourcePath() const {
  return _impl->sourcePath;
}

bool PhPointCloudResource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

bool PhPointCloudResource::saveSource(const std::string &path) const {
  const std::string ext = extensionOf(path);
  const char *extArg = ext.empty() ? nullptr : ext.c_str();
  auto *codec = PhPointCloudCodecs().findIf(
      [&](const PhPointCloudCodecInterface &c) { return c.canEncode(extArg); });
  if (!codec) {
    return false;
  }
  return codec->encode(PhFilePath::resolveString(path), _impl->pointCloud);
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

  // A cloud already in the vertex layout (setPoints, setPackedPoints: every
  // live sensor) goes up as its own bytes. Anything else -- a file decoded in
  // its own layout -- is repacked once, here.
  const bool packed = _impl->pointCloud.isPacked();
  if (!packed) {
    PhByteArray gpuData(static_cast<size_t>(count) * sizeof(GpuPoint));
    auto *dst = reinterpret_cast<GpuPoint *>(gpuData.data());
    PhColor color;
    for (uint32_t i = 0; i < count; ++i) {
      GpuPoint &point = dst[i];
      if (!_impl->pointCloud.readPosition(i, point.position))
        point.position = PhVector3f(0.0f, 0.0f, 0.0f);
      if (!_impl->pointCloud.readColor(i, color))
        color = PhColor::White;
      point.color[0] = PhColor::floatToByte(color.r);
      point.color[1] = PhColor::floatToByte(color.g);
      point.color[2] = PhColor::floatToByte(color.b);
      point.color[3] = PhColor::floatToByte(color.a);
      if (!_impl->pointCloud.readIntensity(i, point.intensity))
        point.intensity = 0.0f;
    }
    _impl->gpuPointData = std::move(gpuData);
  }
  const PhByteArray &upload =
      packed ? _impl->pointCloud.getPointData() : _impl->gpuPointData;

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice()) {
    return;
  }

  const auto needed = static_cast<uint32_t>(upload.size());
  if (_impl->pointBuffer && _impl->pointBuffer->size() >= needed &&
      _impl->pointBuffer->update(upload, 0)) {
    _impl->gpuReady = true;
    clearDirty();
    incrementVersion();
    return;
  }
  if (_impl->pointBuffer) {
    _impl->pointBuffer->destroy();
    _impl->pointBuffer.reset();
  }

  auto *device = gs->getDevice();
  _impl->pointBuffer = device->newBuffer();
  _impl->pointBuffer->setType(PhGpuBufferType::Vertex);
  _impl->pointBuffer->setUsage(_impl->dynamic ? PhGpuBufferUsage::Dynamic
                                              : PhGpuBufferUsage::Static);
  // Headroom for a dynamic cloud, whose size wobbles from frame to frame
  // (more or fewer valid depth readings): without it, every frame a little
  // bigger than the last is a new allocation.
  _impl->pointBuffer->setSize(_impl->dynamic ? needed + needed / 4 : needed);

  if (!_impl->pointBuffer->create()) {
    _impl->pointBuffer.reset();
    return;
  }
  if (!_impl->pointBuffer->update(upload, 0)) {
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

void PhPointCloudResource::onLoad() {
  if (_impl->sourcePath.empty()) {
    return;
  }
  _impl->readPath = _impl->sourcePath;
  const std::string ext = extensionOf(_impl->sourcePath);
  const char *extArg = ext.empty() ? nullptr : ext.c_str();
  auto *codec = PhPointCloudCodecs().findIf(
      [&](const PhPointCloudCodecInterface &c) { return c.canDecode(extArg); });
  if (!codec) {
    return;
  }

  PhPointCloud pointCloud;
  if (codec->decode(PhFilePath::resolveString(_impl->sourcePath), pointCloud)) {
    setPointCloud(std::move(pointCloud));
  }
}

void PhPointCloudResource::onReload() {
  if (_impl->sourcePath.empty()) {
    return;
  }
  onLoad();
}

void PhPointCloudResource::onEdited() {
  if (_impl->sourcePath != _impl->readPath)
    onLoad();
}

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
  PhType<PhPointCloudResource>("PointCloudResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Geometry")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "pcd ply")
      .property("sourcePath", &PhPointCloudResource::getSourcePath,
                &PhPointCloudResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Point Clouds (*.pcd *.ply)")
      .property("dynamic", &PhPointCloudResource::isDynamic,
                &PhPointCloudResource::setDynamic)
      .readonly_property("pointCount", &PhPointCloudResource::getPointCount)
      .readonly_property("isGpuReady", &PhPointCloudResource::isGpuReady)
      .method("prepareGpuResources", &PhPointCloudResource::prepareGpuResources)
      .method("saveSource", &PhPointCloudResource::saveSource);
}
