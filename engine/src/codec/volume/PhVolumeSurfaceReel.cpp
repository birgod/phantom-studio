#include "codec/volume/PhVolumeSurfaceReel.hpp"

#include "codec/3d/PhMeshReel.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhReadAhead.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <utility>

namespace {

std::shared_ptr<PhMesh3d> meshOf(const PhVolumeSurface &surface, bool isZUp) {
  const auto stood = [isZUp](const PhVector3f &v) {
    return isZUp ? PhVector3f(v.x(), v.z(), -v.y()) : v;
  };
  const size_t count = surface.positions.size();
  std::vector<PhMesh3d::Vertex> vertices(count);
  const bool isColored = surface.colors.size() == count;
  for (size_t i = 0; i < count; ++i) {
    vertices[i].position = stood(surface.positions[i]);
    vertices[i].normal = stood(surface.normals[i]);
    vertices[i].color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
    vertices[i].texCoord = PhVector2f(0.0f, 0.0f);
    if (isColored) {
      const PhVector3f &color = surface.colors[i];
      vertices[i].color = PhColor(color.x(), color.y(), color.z(), 1.0f);
    }
  }
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setTopology(PhMesh3d::Topology::Triangles);
  if (surface.triangles.empty())
    return mesh;
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  count * sizeof(vertices[0])),
      static_cast<uint32_t>(count));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(surface.triangles.data()),
                  surface.triangles.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(surface.triangles.size()));
  return mesh;
}

PhReadAhead::Read read(const PhVolumeSurfaceReel::Plan &plan, size_t index) {
  PhReadAhead::Read read;
  const std::string &file = plan.files[index];
  const auto *codec = PhVolumeCodecFor(file);
  PhVolumeSurface surface;
  if (!codec)
    read.error = "Nothing reads such a file: a .vdb needs the OpenVDB plugin.";
  else if (!codec->surface(file, plan.request, surface, read.error) &&
           read.error.empty())
    read.error = "It could not be read.";
  if (!read.error.empty()) {
    read.error = PhFilePath::toUtf8(PhFilePath::fromUtf8(file).filename()) +
                 ": " + read.error;
    return read;
  }
  const auto mesh = meshOf(surface, plan.isZUp);
  read.bytes = mesh->vertexData().size() + mesh->indexData().size();
  read.item = mesh;
  return read;
}

} // namespace

struct PhVolumeSurfaceReel::Impl {
  std::shared_ptr<const Plan> plan = std::make_shared<const Plan>();
  PhReadAhead frames{PhMeshReel::sharedPool()};
};

PhVolumeSurfaceReel::PhVolumeSurfaceReel() : _impl(std::make_unique<Impl>()) {}
PhVolumeSurfaceReel::~PhVolumeSurfaceReel() = default;

void PhVolumeSurfaceReel::setPlan(Plan plan) {
  if (*_impl->plan == plan)
    return;
  _impl->plan = std::make_shared<const Plan>(std::move(plan));
  _impl->frames.setSource(
      _impl->plan->files.size(),
      [plan = _impl->plan](size_t index) { return read(*plan, index); });
}
const PhVolumeSurfaceReel::Plan &PhVolumeSurfaceReel::plan() const {
  return *_impl->plan;
}

namespace {
PhVolumeSurfaceReel::Frame frameOf(const PhReadAhead::Item &item) {
  // Made above, as one that may be changed: whoever draws it has it so.
  return std::const_pointer_cast<PhMesh3d>(
      std::static_pointer_cast<const PhMesh3d>(item));
}
} // namespace

PhVolumeSurfaceReel::Frame
PhVolumeSurfaceReel::frame(size_t index, bool isBackwards, bool goesRound) {
  return frameOf(_impl->frames.get(index, isBackwards, goesRound));
}
PhVolumeSurfaceReel::Frame PhVolumeSurfaceReel::findFrame(size_t index) const {
  return frameOf(_impl->frames.find(index));
}
bool PhVolumeSurfaceReel::isBroken(size_t index) const {
  return _impl->frames.isBroken(index);
}
std::string PhVolumeSurfaceReel::error() const { return _impl->frames.error(); }
void PhVolumeSurfaceReel::release() { _impl->frames.release(); }
