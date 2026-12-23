#include "resource/3d/PhPointCloudResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "codec/PhCodecs.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhGpuPoints.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

static_assert(sizeof(PhPointCloudResource::GpuPoint) == 20);

// Repacked once into the vertex layout: a cloud decoded from a file comes in
// its own. A packed one (every live sensor) goes up as its own bytes.
PhByteArray packForGpu(const PhPointCloud &cloud) {
  const uint32_t count = cloud.pointCount();
  PhByteArray packed(static_cast<size_t>(count) *
                     sizeof(PhPointCloudResource::GpuPoint));
  auto *dst = reinterpret_cast<PhPointCloudResource::GpuPoint *>(packed.data());
  PhColor color;
  for (uint32_t i = 0; i < count; ++i) {
    auto &point = dst[i];
    if (!cloud.readPosition(i, point.position))
      point.position = PhVector3f(0.0f, 0.0f, 0.0f);
    if (!cloud.readColor(i, color))
      color = PhColor::White;
    point.color[0] = PhColor::floatToByte(color.r);
    point.color[1] = PhColor::floatToByte(color.g);
    point.color[2] = PhColor::floatToByte(color.b);
    point.color[3] = PhColor::floatToByte(color.a);
    if (!cloud.readIntensity(i, point.intensity))
      point.intensity = 0.0f;
  }
  return packed;
}

// Destroyed with its last holder: a draw that took it keeps it whole.
std::shared_ptr<PhGpuBuffer> sharedBuffer(std::unique_ptr<PhGpuBuffer> buffer) {
  return std::shared_ptr<PhGpuBuffer>(buffer.release(), [](PhGpuBuffer *each) {
    each->destroy();
    delete each;
  });
}

struct PhPointCloudResource::Impl {
  // Replaced whole, never written: a reader holding the one before keeps it.
  std::shared_ptr<const PhPointCloud> pointCloud =
      std::make_shared<PhPointCloud>();
  // The cloud in the vertex layout, when it is not already (packForGpu).
  std::shared_ptr<const PhByteArray> gpuPointData;
  std::string sourcePath;
  // The file last read: an edit reads again only when the path moved off it.
  std::string readPath;
  std::shared_ptr<PhGpuBuffer> pointBuffer;
  // In place of the cloud, when there are any.
  std::shared_ptr<const PhGpuPoints> gpuPoints;
  // The cloud is the file's, as read: it can be let go and read again.
  std::atomic<bool> cloudFromSource{false};
  bool gpuReady = false;
  bool dynamic = false;
  mutable std::mutex gpuMutex;
};

PhPointCloudResource::PhPointCloudResource()
    : _impl(std::make_unique<Impl>()) {}

PhPointCloudResource::~PhPointCloudResource() = default;

void PhPointCloudResource::setPointCloud(PhPointCloud pointCloud) {
  _impl->cloudFromSource = false;
  auto next = std::make_shared<const PhPointCloud>(std::move(pointCloud));
  // Packed here, on the thread that hands it over (a loading thread for a
  // file), not in the draw that uploads it.
  auto packed = next->isPacked()
                    ? nullptr
                    : std::make_shared<const PhByteArray>(packForGpu(*next));
  {
    std::lock_guard lock(_impl->gpuMutex);
    _impl->pointCloud = std::move(next);
    _impl->gpuPointData = std::move(packed);
    _impl->gpuPoints.reset();
    // A dynamic cloud keeps its buffer to refill (prepareGpuResources); any
    // other lets go of it -- a draw that took it still has it whole.
    if (!_impl->dynamic)
      _impl->pointBuffer.reset();
    _impl->gpuReady = false;
  }
  // Outside the lock: a listener may well ask how many points there are.
  markDirty();
  notifyPropertyChanged("pointCount");
}

void PhPointCloudResource::setGpuPoints(
    std::shared_ptr<const PhGpuPoints> points) {
  if (!points) {
    setPointCloud({});
    return;
  }
  _impl->cloudFromSource = false;
  bool others = false;
  {
    std::lock_guard lock(_impl->gpuMutex);
    others = !_impl->gpuPoints || _impl->gpuPoints->count() != points->count();
    if (!_impl->gpuPoints) {
      _impl->pointCloud = std::make_shared<const PhPointCloud>();
      _impl->gpuPointData.reset();
      _impl->pointBuffer.reset();
    }
    _impl->gpuPoints = std::move(points);
    _impl->gpuReady = true;
  }
  incrementVersion();
  if (others)
    notifyPropertyChanged("pointCount");
}

std::shared_ptr<const PhPointCloud> PhPointCloudResource::pointCloud() const {
  std::lock_guard lock(_impl->gpuMutex);
  return _impl->pointCloud;
}

PhPointCloudResource::Draw PhPointCloudResource::takeDraw() const {
  const_cast<PhPointCloudResource *>(this)->prepareGpuResources();
  std::lock_guard lock(_impl->gpuMutex);
  Draw draw;
  if (const auto &points = _impl->gpuPoints) {
    draw.buffer = points->buffer();
    draw.count = points->count();
    draw.bounds = points->bounds();
    draw.layout = PhPointLayout::Full;
    draw.largest = points->largest();
    return draw;
  }
  draw.buffer = _impl->pointBuffer;
  draw.count = _impl->pointCloud->pointCount();
  draw.bounds = _impl->pointCloud->bounds();
  if (!draw.buffer)
    draw.count = 0;
  return draw;
}

void PhPointCloudResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened) {
    return;
  }
  // The cloud there stays until the new one is read (onEdited), so a draw
  // never meets none in between.
  _impl->sourcePath = shortened;
  notifyPropertyChanged("sourcePath");
}

const std::string &PhPointCloudResource::sourcePath() const {
  return _impl->sourcePath;
}

bool PhPointCloudResource::loadSource(const std::string &path) {
  setSourcePath(path);
  // A loaded one is told by reading the new file (in the background).
  if (isLoaded())
    edited();
  return true;
}

bool PhPointCloudResource::saveSource(const std::string &path) const {
  {
    // Not an empty file for points nobody but the GPU has.
    std::lock_guard lock(_impl->gpuMutex);
    if (_impl->gpuPoints)
      return false;
  }
  return PhWritePointCloud(path, *pointCloud());
}

uint32_t PhPointCloudResource::pointCount() const {
  std::lock_guard lock(_impl->gpuMutex);
  return _impl->gpuPoints ? _impl->gpuPoints->count()
                          : _impl->pointCloud->pointCount();
}

PhAABB PhPointCloudResource::localBounds() const {
  std::lock_guard lock(_impl->gpuMutex);
  return _impl->gpuPoints ? _impl->gpuPoints->bounds()
                          : _impl->pointCloud->bounds();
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
  if (_impl->gpuReady)
    return;
  const uint32_t count = _impl->pointCloud->pointCount();
  if (count == 0)
    return;
  const PhByteArray &upload = _impl->gpuPointData
                                  ? *_impl->gpuPointData
                                  : _impl->pointCloud->pointData();

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return;

  const auto needed = static_cast<uint32_t>(upload.size());
  // A dynamic cloud is replaced every frame (a live sensor): its buffer is
  // refilled while it is big enough, rather than a new GPU allocation per
  // frame. Only one nobody else holds: a draw that took it reads it whole.
  if (_impl->dynamic && _impl->pointBuffer &&
      _impl->pointBuffer.use_count() == 1 &&
      _impl->pointBuffer->size() >= needed &&
      _impl->pointBuffer->update(upload, 0)) {
    _impl->gpuReady = true;
    clearDirty();
    incrementVersion();
    return;
  }

  auto buffer = gs->device()->newBuffer();
  buffer->setType(PhGpuBufferType::Vertex);
  buffer->setComputeReadable(true);
  buffer->setUsage(_impl->dynamic ? PhGpuBufferUsage::Dynamic
                                  : PhGpuBufferUsage::Static);
  // Headroom for a dynamic cloud, whose size wobbles from frame to frame
  // (more or fewer valid depth readings): without it, every frame a little
  // bigger than the last is a new allocation.
  buffer->setSize(_impl->dynamic ? needed + needed / 4 : needed);
  if (!buffer->create())
    return;
  auto shared = sharedBuffer(std::move(buffer));
  if (!shared->update(upload, 0))
    return;
  _impl->pointBuffer = std::move(shared);
  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
}

PhGpuBuffer *PhPointCloudResource::pointBuffer() const {
  const_cast<PhPointCloudResource *>(this)->prepareGpuResources();
  std::lock_guard lock(_impl->gpuMutex);
  return _impl->gpuPoints ? _impl->gpuPoints->buffer().get()
                          : _impl->pointBuffer.get();
}

bool PhPointCloudResource::isGpuReady() const { return _impl->gpuReady; }

void PhPointCloudResource::onLoad() {
  if (_impl->sourcePath.empty()) {
    return;
  }
  _impl->readPath = _impl->sourcePath;
  PhPointCloud pointCloud;
  if (PhReadPointCloud(_impl->sourcePath, pointCloud)) {
    setPointCloud(std::move(pointCloud));
    _impl->cloudFromSource = true;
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
  if (isDirty() && pointCount() > 0)
    prepareGpuResources();
}

bool PhPointCloudResource::loadsInBackground() const {
  return !_impl->sourcePath.empty();
}

void PhPointCloudResource::onDisable() {}

size_t PhPointCloudResource::contentBytes() const {
  std::lock_guard lock(_impl->gpuMutex);
  size_t bytes = _impl->pointCloud->pointData().size();
  if (_impl->gpuPointData)
    bytes += _impl->gpuPointData->size();
  return bytes;
}

bool PhPointCloudResource::canReleaseContent() const {
  std::lock_guard lock(_impl->gpuMutex);
  return _impl->cloudFromSource && !_impl->dynamic &&
         !_impl->sourcePath.empty() && _impl->readPath == _impl->sourcePath;
}

void PhPointCloudResource::onUnload() {
  std::lock_guard lock(_impl->gpuMutex);
  _impl->pointCloud = std::make_shared<PhPointCloud>();
  _impl->gpuPointData.reset();
  _impl->gpuPoints.reset();
  _impl->pointBuffer.reset();
  _impl->gpuReady = false;
  _impl->cloudFromSource = false;
}

PH_REGISTRATION {
  PhType<PhPointCloudResource>("PointCloudResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Geometry")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Extensions, "pcd ply")
      .typeMeta(PhMeta::ShownBy, "PointCloudRendererComponent3d pointCloud")
      .property("sourcePath", &PhPointCloudResource::sourcePath,
                &PhPointCloudResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Point Clouds (*.pcd *.ply)")
      .property("dynamic", &PhPointCloudResource::isDynamic,
                &PhPointCloudResource::setDynamic)
      .readOnlyProperty("pointCount", &PhPointCloudResource::pointCount)
      .readOnlyProperty("isGpuReady", &PhPointCloudResource::isGpuReady)
      .method("prepareGpuResources", &PhPointCloudResource::prepareGpuResources)
      .method("saveSource", &PhPointCloudResource::saveSource);
}
