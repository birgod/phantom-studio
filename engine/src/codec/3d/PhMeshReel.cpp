#include "codec/3d/PhMeshReel.hpp"

#include "codec/3d/PhDecodedMesh.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhReadAhead.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <mutex>
#include <thread>
#include <utility>

namespace {

constexpr size_t kRoom = size_t(1) << 30;
constexpr unsigned kMostReaders = 4;

// One for all that play, for as long as anything does.
std::shared_ptr<PhReadAhead::Pool> sharedPool() {
  static std::mutex mutex;
  static std::weak_ptr<PhReadAhead::Pool> shared;
  const std::lock_guard lock(mutex);
  auto pool = shared.lock();
  if (!pool) {
    pool = std::make_shared<PhReadAhead::Pool>(
        kRoom,
        std::clamp(std::thread::hardware_concurrency() / 3, 1u, kMostReaders));
    shared = pool;
  }
  return pool;
}

PhReadAhead::Read read(const PhMeshMotion &source, size_t index) {
  PhReadAhead::Read read;
  const auto *codec = Ph3dCodecForExtension(
      PhFilePath::toUtf8(PhFilePath::fromUtf8(source.file).extension()));
  Ph3dDecodeMoment decoded;
  if (!codec) {
    read.error = "nothing here reads such a file";
    return read;
  }
  if (!codec->decodeMoment(source.file, source.params, source.key, index,
                           decoded, read.error))
    return read;
  auto moment = std::make_shared<PhMeshReel::Moment>();
  if (decoded.positions.empty()) {
    moment->mesh = phMeshFromDecoded(decoded.mesh, source.unlit);
    read.bytes = moment->mesh->vertexData().size() +
                 moment->mesh->indexData().size() +
                 moment->mesh->secondTexCoords().size() * sizeof(PhVector2f);
  } else {
    moment->positions = std::move(decoded.positions);
    moment->normals = std::move(decoded.normals);
    read.bytes = (moment->positions.size() + moment->normals.size()) *
                 sizeof(PhVector3f);
  }
  read.item = std::move(moment);
  return read;
}

} // namespace

struct PhMeshReel::Impl {
  Source source;
  PhReadAhead frames{sharedPool()};
};

PhMeshReel::PhMeshReel() : _impl(std::make_unique<Impl>()) {}
PhMeshReel::~PhMeshReel() = default;

void PhMeshReel::setSource(Source source) {
  if (_impl->source == source)
    return;
  _impl->source = std::move(source);
  _impl->frames.setSource(
      _impl->source ? _impl->source->times.size() : 0,
      [source = _impl->source](size_t index) { return read(*source, index); });
}
const PhMeshReel::Source &PhMeshReel::source() const { return _impl->source; }

PhMeshReel::Frame PhMeshReel::frame(size_t index, bool isBackwards) {
  return std::static_pointer_cast<const Moment>(
      _impl->frames.get(index, isBackwards, true));
}

PhMeshReel::Frame PhMeshReel::findFrame(size_t index) const {
  return std::static_pointer_cast<const Moment>(_impl->frames.find(index));
}

bool PhMeshReel::isBroken(size_t index) const {
  return _impl->frames.isBroken(index);
}

std::string PhMeshReel::error() const { return _impl->frames.error(); }

void PhMeshReel::release() { _impl->frames.release(); }
