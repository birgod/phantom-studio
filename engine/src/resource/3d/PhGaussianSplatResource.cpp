#include "resource/3d/PhGaussianSplatResource.hpp"

#include "PhEngine.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "math/PhHalf.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <mutex>

namespace {

// One splat as the vertex stage reads it (gaussian_splat.vert.hlsl).
struct GpuSplat {
  float position[3];
  float opacity;
  // The covariance R S S^T R^T: xx xy xz yy, then yz zz.
  float covA[4];
  float covB[4];
  float color[4];
};
static_assert(sizeof(GpuSplat) == 64);

// The splats, laid out for the GPU: made on the thread that hands them over
// (a loading thread for a file), not in the draw that uploads them.
struct Packed {
  PhByteArray splats;
  PhByteArray sh;
  uint32_t shStride = 0;
  std::shared_ptr<const std::vector<PhVector3f>> centres;
};

Packed pack(const PhGaussianSplats &splats) {
  Packed out;
  const size_t count = splats.size();
  out.splats = PhByteArray(count * sizeof(GpuSplat));
  auto *gpu = reinterpret_cast<GpuSplat *>(out.splats.data());
  auto centres = std::make_shared<std::vector<PhVector3f>>(count);
  for (size_t i = 0; i < count; ++i) {
    const PhGaussianSplat &splat = splats.splats[i];
    const Eigen::Matrix3f r =
        splat.rotation.normalized().toRotationMatrix().toEigen();
    const Eigen::Vector3f s = splat.scale.toEigen();
    const Eigen::Matrix3f cov =
        r * s.cwiseProduct(s).asDiagonal() * r.transpose();
    GpuSplat &g = gpu[i];
    g.position[0] = splat.position.x();
    g.position[1] = splat.position.y();
    g.position[2] = splat.position.z();
    g.opacity = splat.color.a;
    g.covA[0] = cov(0, 0);
    g.covA[1] = cov(0, 1);
    g.covA[2] = cov(0, 2);
    g.covA[3] = cov(1, 1);
    g.covB[0] = cov(1, 2);
    g.covB[1] = cov(2, 2);
    g.covB[2] = g.covB[3] = 0.0f;
    g.color[0] = splat.color.r;
    g.color[1] = splat.color.g;
    g.color[2] = splat.color.b;
    g.color[3] = 1.0f;
    (*centres)[i] = splat.position;
  }
  out.centres = std::move(centres);
  const int rest = PhGaussianSplats::restCoefficients(splats.shDegree);
  if (rest > 0 && splats.sh.size() == count * rest * 3) {
    // Halves, two to a word.
    out.shStride = static_cast<uint32_t>((rest * 3 + 1) / 2);
    out.sh = PhByteArray(count * out.shStride * sizeof(uint32_t));
    auto *halves = reinterpret_cast<uint16_t *>(out.sh.data());
    for (size_t i = 0; i < count; ++i)
      for (int k = 0; k < rest * 3; ++k)
        halves[i * out.shStride * 2 + k] =
            phFloatToHalf(splats.sh[i * rest * 3 + k]);
  }
  return out;
}

// Destroyed with its last holder: a draw that took it keeps it whole.
std::shared_ptr<PhGpuBuffer> uploaded(const PhByteArray &bytes) {
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice() || bytes.empty())
    return nullptr;
  auto buffer = gs->getDevice()->newBuffer();
  buffer->setType(PhGpuBufferType::Storage);
  buffer->setUsage(PhGpuBufferUsage::Static);
  buffer->setSize(static_cast<uint32_t>(bytes.size()));
  if (!buffer->create())
    return nullptr;
  std::shared_ptr<PhGpuBuffer> shared(buffer.release(), [](PhGpuBuffer *each) {
    each->destroy();
    delete each;
  });
  return shared->update(bytes, 0) ? shared : nullptr;
}

} // namespace

struct PhGaussianSplatResource::Impl {
  mutable std::mutex mutex;
  std::shared_ptr<const PhGaussianSplats> splats =
      std::make_shared<PhGaussianSplats>();
  std::shared_ptr<const Packed> packed;
  std::shared_ptr<PhGpuBuffer> splatBuffer, shBuffer;
  bool gpuReady = false;
  std::string sourcePath;
  // The file last read: an edit reads again only when the path moved off it.
  std::string readPath;
  std::string problem;
  std::atomic<bool> fromSource{false};
};

PhGaussianSplatResource::PhGaussianSplatResource()
    : _impl(std::make_unique<Impl>()) {}

PhGaussianSplatResource::~PhGaussianSplatResource() = default;

void PhGaussianSplatResource::setSplats(PhGaussianSplats splats) {
  _impl->fromSource = false;
  auto next = std::make_shared<const PhGaussianSplats>(std::move(splats));
  auto packed = std::make_shared<const Packed>(pack(*next));
  {
    std::lock_guard lock(_impl->mutex);
    _impl->splats = std::move(next);
    _impl->packed = std::move(packed);
    _impl->splatBuffer.reset();
    _impl->shBuffer.reset();
    _impl->gpuReady = false;
  }
  markDirty();
  notifyPropertyChanged("splatCount");
}

std::shared_ptr<const PhGaussianSplats>
PhGaussianSplatResource::getSplats() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->splats;
}

void PhGaussianSplatResource::setSourcePath(const std::string &path) {
  if (_impl->sourcePath == path)
    return;
  _impl->sourcePath = path;
  notifyPropertyChanged("sourcePath");
}

const std::string &PhGaussianSplatResource::getSourcePath() const {
  return _impl->sourcePath;
}

bool PhGaussianSplatResource::loadSource(const std::string &path) {
  setSourcePath(path);
  onLoad();
  return !_impl->splats->empty();
}

bool PhGaussianSplatResource::saveSource(const std::string &path) const {
  std::string ext = std::filesystem::path(path).extension().string();
  if (!ext.empty() && ext.front() == '.')
    ext.erase(ext.begin());
  std::ranges::transform(ext, ext.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  auto *codec = PhSplatCodecs().findIf(
      [&](const PhSplatCodecInterface &c) { return c.canEncode(ext); });
  std::string error;
  if (!codec || !codec->encode(path, *getSplats(), error)) {
    PH_LOG_ERROR("{}: {}", path,
                 codec ? error : "no codec writes ." + ext + " splats");
    return false;
  }
  return true;
}

uint32_t PhGaussianSplatResource::getSplatCount() const {
  return static_cast<uint32_t>(getSplats()->size());
}

int PhGaussianSplatResource::getShDegree() const {
  return getSplats()->shDegree;
}

PhAABB PhGaussianSplatResource::getLocalBounds() const {
  return getSplats()->bounds();
}

const std::string &PhGaussianSplatResource::getProblem() const {
  return _impl->problem;
}

bool PhGaussianSplatResource::claimsFile(const std::string &path) {
  return PhSplatCodecFor(path) != nullptr;
}

PhGaussianSplatResource::Draw
PhGaussianSplatResource::takeDraw(bool upload) const {
  std::lock_guard lock(_impl->mutex);
  Draw draw;
  if (!_impl->packed || _impl->splats->empty())
    return draw;
  if (!_impl->gpuReady) {
    if (!upload)
      return draw;
    _impl->splatBuffer = uploaded(_impl->packed->splats);
    _impl->shBuffer = uploaded(_impl->packed->sh);
    _impl->gpuReady = _impl->splatBuffer != nullptr;
    if (!_impl->gpuReady)
      return draw;
  }
  draw.splats = _impl->splatBuffer;
  draw.sh = _impl->shBuffer;
  draw.centres = _impl->packed->centres;
  draw.count = static_cast<uint32_t>(_impl->splats->size());
  draw.shDegree = _impl->shBuffer ? _impl->splats->shDegree : 0;
  draw.shStride = _impl->packed->shStride;
  return draw;
}

void PhGaussianSplatResource::onLoad() {
  if (_impl->sourcePath.empty())
    return;
  _impl->readPath = _impl->sourcePath;
  const std::string path = PhFilePath::resolveString(_impl->sourcePath);
  auto *codec = PhSplatCodecFor(path);
  PhGaussianSplats splats;
  std::string error;
  if (!codec || !codec->decode(path, splats, error)) {
    _impl->problem = codec ? error : "Not a file of Gaussian splats.";
    PH_LOG_ERROR("{}: {}", _impl->sourcePath, _impl->problem);
    // Not the splats of the file before: nothing.
    setSplats({});
    return;
  }
  _impl->problem.clear();
  setSplats(std::move(splats));
  _impl->fromSource = true;
}

void PhGaussianSplatResource::onReload() { onLoad(); }

void PhGaussianSplatResource::onEdited() {
  if (_impl->sourcePath != _impl->readPath)
    onLoad();
}

void PhGaussianSplatResource::onUnload() {
  std::lock_guard lock(_impl->mutex);
  _impl->splats = std::make_shared<PhGaussianSplats>();
  _impl->packed.reset();
  _impl->splatBuffer.reset();
  _impl->shBuffer.reset();
  _impl->gpuReady = false;
  _impl->fromSource = false;
}

bool PhGaussianSplatResource::loadsInBackground() const {
  return !_impl->sourcePath.empty();
}

size_t PhGaussianSplatResource::contentBytes() const {
  std::lock_guard lock(_impl->mutex);
  size_t bytes = _impl->splats->size() * sizeof(PhGaussianSplat) +
                 _impl->splats->sh.size() * sizeof(float);
  if (_impl->packed)
    bytes += _impl->packed->splats.size() + _impl->packed->sh.size();
  return bytes;
}

bool PhGaussianSplatResource::canReleaseContent() const {
  return _impl->fromSource && !_impl->sourcePath.empty() &&
         _impl->readPath == _impl->sourcePath;
}

PH_REGISTRATION {
  PhType<PhGaussianSplatResource>("GaussianSplatResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Geometry")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "splat ply")
      .type_meta(PhMeta::ClaimsFile, std::string("claimsFile"))
      .type_meta(PhMeta::AssetIcon, "sparkles")
      .type_meta(PhMeta::ShownBy,
                 std::string("GaussianSplatRendererComponent3d splats"))
      .type_meta(PhMeta::Description,
                 "A Gaussian splatted scene: from a 3DGS .ply or a .splat, "
                 "drawn by the Gaussian Splat renderer.")
      .static_method("claimsFile", &PhGaussianSplatResource::claimsFile)
      .meta(PhMeta::Internal, true)
      .meta(PhMeta::Description,
            "Whether the file at a path is one of Gaussian splats.")
      .property("sourcePath", &PhGaussianSplatResource::getSourcePath,
                &PhGaussianSplatResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Gaussian Splats (*.ply *.splat)")
      .meta(PhMeta::Description,
            "The file the splats are read from: a 3DGS .ply or a .splat.")
      .readonly_property("splatCount", &PhGaussianSplatResource::getSplatCount)
      .meta(PhMeta::Description, "How many splats there are.")
      .readonly_property("shDegree", &PhGaussianSplatResource::getShDegree)
      .meta(PhMeta::Description,
            "The degree of the splats' spherical harmonics: 0 is one colour "
            "from anywhere, up to 3.")
      .readonly_property("problem", &PhGaussianSplatResource::getProblem)
      .meta(PhMeta::Description, "Why the file did not read, when it did not.")
      .method("saveSource", &PhGaussianSplatResource::saveSource)
      .meta(PhMeta::Description,
            "Write the splats to a file, in the format its extension names "
            "(.ply or .splat).");
}
