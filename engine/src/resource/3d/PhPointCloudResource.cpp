#include "resource/3d/PhPointCloudResource.hpp"

#include "PhEngine.hpp"
#include "codec/PhCodecs.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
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

// Repacked once into the vertex layout: a cloud decoded from a file comes in
// its own. A packed one (every live sensor) goes up as its own bytes.
PhByteArray packForGpu(const PhPointCloud &cloud) {
  const uint32_t count = cloud.getPointCount();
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

std::shared_ptr<const PhPointCloud>
PhPointCloudResource::getPointCloud() const {
  std::lock_guard lock(_impl->gpuMutex);
  return _impl->pointCloud;
}

PhPointCloudResource::Draw PhPointCloudResource::takeDraw() const {
  const_cast<PhPointCloudResource *>(this)->prepareGpuResources();
  std::lock_guard lock(_impl->gpuMutex);
  Draw draw;
  draw.buffer = _impl->pointBuffer;
  draw.count = _impl->pointCloud->getPointCount();
  draw.bounds = _impl->pointCloud->getBounds();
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

const std::string &PhPointCloudResource::getSourcePath() const {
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
  const std::string ext = extensionOf(path);
  const char *extArg = ext.empty() ? nullptr : ext.c_str();
  auto *codec = PhPointCloudCodecs().findIf(
      [&](const PhPointCloudCodecInterface &c) { return c.canEncode(extArg); });
  if (!codec) {
    return false;
  }
  return codec->encode(PhFilePath::resolveString(path), *getPointCloud());
}

uint32_t PhPointCloudResource::getPointCount() const {
  return getPointCloud()->getPointCount();
}

PhAABB PhPointCloudResource::getLocalBounds() const {
  return getPointCloud()->getBounds();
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
  const uint32_t count = _impl->pointCloud->getPointCount();
  if (count == 0)
    return;
  const PhByteArray &upload = _impl->gpuPointData
                                  ? *_impl->gpuPointData
                                  : _impl->pointCloud->getPointData();

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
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

  auto buffer = gs->getDevice()->newBuffer();
  buffer->setType(PhGpuBufferType::Vertex);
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

PhGpuBuffer *PhPointCloudResource::getPointBuffer() const {
  const_cast<PhPointCloudResource *>(this)->prepareGpuResources();
  std::lock_guard lock(_impl->gpuMutex);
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
  if (isDirty() && getPointCount() > 0)
    prepareGpuResources();
}

bool PhPointCloudResource::loadsInBackground() const {
  return !_impl->sourcePath.empty();
}

void PhPointCloudResource::onDisable() {}

size_t PhPointCloudResource::contentBytes() const {
  std::lock_guard lock(_impl->gpuMutex);
  size_t bytes = _impl->pointCloud->getPointData().size();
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
  _impl->pointBuffer.reset();
  _impl->gpuReady = false;
  _impl->cloudFromSource = false;
}

PH_REGISTRATION {
  PhType<PhPointCloudResource>("PointCloudResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Geometry")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "pcd ply")
      .type_meta(PhMeta::ShownBy,
                 std::string("PointCloudRendererComponent3d pointCloud"))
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
