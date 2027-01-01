#include "scene/3d/components/PhMovingMeshComponent3d.hpp"

#include "codec/3d/PhMeshReel.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhShowClock.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhMeshMotion3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <optional>
#include <utility>
#include <vector>

namespace {

using Vertex = PhMesh3d::Vertex;

// A moment that is one of the file's but for its rounding is that one.
constexpr double kSame = 1e-4;

// Which of the times it is, and how far on the way to the next.
struct Place {
  size_t index = 0;
  float share = 0.0f;
  bool operator==(const Place &) const = default;
};

Place placeOf(const std::vector<double> &times, double time) {
  const auto after = std::ranges::upper_bound(times, time + kSame);
  if (after == times.begin())
    return {};
  const size_t index = static_cast<size_t>(after - times.begin()) - 1;
  if (after == times.end())
    return {index, 0.0f};
  const double since = time - times[index];
  return {index, since <= kSame
                     ? 0.0f
                     : static_cast<float>(since / (*after - times[index]))};
}

PhVector3f between(const PhVector3f &a, const PhVector3f &b, float share) {
  return a + (b - a) * share;
}

PhVector3f wayBetween(const PhVector3f &a, const PhVector3f &b, float share) {
  const PhVector3f way = between(a, b, share);
  const float length = way.norm();
  return length > 1e-10f ? PhVector3f(way / length) : a;
}

// The same triangles of as many vertices.
bool isLaidAlike(const PhMesh3d &a, const PhMesh3d &b) {
  return a.vertexCount() == b.vertexCount() &&
         a.indexCount() == b.indexCount() &&
         (a.indexData().empty() ||
          std::memcmp(a.indexData().data(), b.indexData().data(),
                      a.indexData().size()) == 0);
}

// `mesh` with these for its own.
std::shared_ptr<PhMesh3d> withVertices(const PhMesh3d &mesh,
                                       const std::vector<Vertex> &vertices) {
  auto made = std::make_shared<PhMesh3d>();
  made->setTopology(mesh.topology());
  made->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(Vertex)),
      static_cast<uint32_t>(vertices.size()));
  if (mesh.indexCount() > 0)
    made->setIndexData(mesh.indexData(), mesh.indexCount());
  for (const auto &subMesh : mesh.subMeshes())
    made->addSubMesh(subMesh);
  made->setSecondTexCoords(mesh.secondTexCoords());
  return made;
}

// Null where the moments are not of `own`.
std::shared_ptr<PhMesh3d> meshBetween(const PhMesh3d &own,
                                      const PhMeshReel::Moment &from,
                                      const PhMeshReel::Moment *to,
                                      float share) {
  if (from.mesh) {
    if (!to || !to->mesh || !isLaidAlike(*from.mesh, *to->mesh))
      return from.mesh;
    std::vector<Vertex> vertices(from.mesh->vertices().begin(),
                                 from.mesh->vertices().end());
    const auto next = to->mesh->vertices();
    for (size_t i = 0; i < vertices.size(); ++i) {
      Vertex &v = vertices[i];
      const Vertex &w = next[i];
      v.position = between(v.position, w.position, share);
      v.normal = wayBetween(v.normal, w.normal, share);
      v.color = PhColor(std::lerp(v.color.r, w.color.r, share),
                        std::lerp(v.color.g, w.color.g, share),
                        std::lerp(v.color.b, w.color.b, share),
                        std::lerp(v.color.a, w.color.a, share));
      v.texCoord = v.texCoord + (w.texCoord - v.texCoord) * share;
    }
    return withVertices(*from.mesh, vertices);
  }
  const size_t count = own.vertexCount();
  const auto fits = [&](const PhMeshReel::Moment &moment) {
    return moment.positions.size() == count &&
           (moment.normals.empty() || moment.normals.size() == count);
  };
  if (!fits(from))
    return nullptr;
  if (to && (!fits(*to) || to->normals.size() != from.normals.size()))
    to = nullptr;
  std::vector<Vertex> vertices(own.vertices().begin(), own.vertices().end());
  for (size_t i = 0; i < count; ++i) {
    vertices[i].position =
        to ? between(from.positions[i], to->positions[i], share)
           : from.positions[i];
    if (!from.normals.empty())
      vertices[i].normal =
          to ? wayBetween(from.normals[i], to->normals[i], share)
             : from.normals[i];
  }
  return withVertices(own, vertices);
}

} // namespace

struct PhMovingMeshComponent3d::Impl {
  PhRef<PhMeshMotion3dResource> motion;
  double time = 0.0;
  bool isSmooth = true;
  PhStatus status;

  PhMeshReel reel;
  size_t asked = 0; // for last
  bool isBehind = false;

  std::shared_ptr<PhMesh3dResource> moved;
  // What it was made of.
  std::shared_ptr<const PhMesh3d> own;
  std::optional<Place> place;

  void letGo() {
    moved.reset();
    own.reset();
    place.reset();
    isBehind = false;
  }
};

PhMovingMeshComponent3d::PhMovingMeshComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}
PhMovingMeshComponent3d::~PhMovingMeshComponent3d() = default;

PhRef<PhMeshMotion3dResource> PhMovingMeshComponent3d::motion() const {
  return _impl->motion;
}

void PhMovingMeshComponent3d::setMotion(PhRef<PhMeshMotion3dResource> motion) {
  if (_impl->motion.shared() == motion.shared())
    return;
  _impl->motion = std::move(motion);
  notifyPropertyChanged("motion");
}

double PhMovingMeshComponent3d::time() const { return _impl->time; }

void PhMovingMeshComponent3d::setTime(double time) {
  if (!std::isfinite(time) || _impl->time == time)
    return;
  _impl->time = time;
  notifyPropertyChanged("time");
}

bool PhMovingMeshComponent3d::isSmooth() const { return _impl->isSmooth; }

void PhMovingMeshComponent3d::setSmooth(bool smooth) {
  if (_impl->isSmooth == smooth)
    return;
  _impl->isSmooth = smooth;
  notifyPropertyChanged("smooth");
}

double PhMovingMeshComponent3d::duration() const {
  const auto *motion = _impl->motion.get();
  return motion ? motion->duration() : 0.0;
}

PhDiagnostic PhMovingMeshComponent3d::status() const {
  return _impl->status.get();
}

PhMesh3dResource *PhMovingMeshComponent3d::movedMesh() const {
  return _impl->place ? _impl->moved.get() : nullptr;
}

void PhMovingMeshComponent3d::move() {
  Impl &impl = *_impl;
  const auto *motion = impl.motion.get();
  const auto *component =
      node() ? node()->getComponent<PhMeshComponent3d>() : nullptr;
  const PhMesh3dResource *still = component ? component->mesh().get() : nullptr;
  const auto source = motion ? motion->source() : nullptr;
  if (!still || !source || source->times.empty()) {
    impl.letGo();
    impl.reel.setSource(nullptr);
    if (!still)
      impl.status.error("No mesh to move: add a Mesh beside it.");
    else
      impl.status.info("Comes with a model whose mesh moves by itself.");
    return;
  }
  const std::shared_ptr<const PhMesh3d> own = still->mesh();
  if (impl.reel.source() != source) {
    impl.reel.setSource(source);
    impl.place.reset();
  }
  const auto &times = source->times;
  Place place = placeOf(times, impl.time);
  if (!impl.isSmooth)
    place.share = 0.0f;

  // The way it goes, over the end too.
  const bool isBackwards = place.index < impl.asked
                               ? impl.asked - place.index < times.size() / 2
                               : place.index - impl.asked > times.size() / 2;
  impl.asked = place.index;
  PhMeshReel::Frame from, to;
  const bool needsNext = place.share > 0.0f;
  // ⚠️ Whether it is broken first: it may be read between the two questions.
  const auto isThere = [&](size_t index, PhMeshReel::Frame &frame) {
    const bool isBroken = impl.reel.isBroken(index);
    frame = impl.reel.findFrame(index);
    return frame || isBroken;
  };
  const auto isAllThere = [&] {
    return isThere(place.index, from) &&
           (!needsNext || isThere(place.index + 1, to));
  };
  impl.reel.frame(place.index, isBackwards);
  impl.isBehind = !isAllThere();
  if (impl.isBehind && PhShowClock::isDriven())
    impl.isBehind = !PhShowClock::waitUntil(
        std::format("{} of {}", source->key, source->file), isAllThere);

  if (impl.isBehind) {
    // The one before is still what is seen.
    if (impl.place)
      impl.status.warning(
          "The file is read more slowly than it plays: moments "
          "are left out until they have been read once. A movie "
          "render waits for each.");
    else
      impl.status.info("Reading the file");
    return;
  }
  if (!from) {
    impl.letGo();
    impl.status.error(impl.reel.error());
    return;
  }
  if (impl.place != place || impl.own != own) {
    auto mesh = meshBetween(*own, *from, to.get(), place.share);
    if (!mesh) {
      // Its own was let go and is on its way back, or the file is another.
      if (own->isValid())
        impl.status.error("The file has other points than the mesh: reload "
                          "the model.");
      impl.place.reset();
      return;
    }
    if (!impl.moved)
      impl.moved = std::make_shared<PhMesh3dResource>();
    impl.moved->setMesh(std::move(mesh));
    // Uploaded here, outside any render pass, rather than at the first draw.
    impl.moved->prepareGpuResources();
    impl.own = own;
    impl.place = place;
  }
  impl.status.ok(std::format("Moment {} of {}: {} vertices", place.index + 1,
                             times.size(), impl.moved->vertexCount()));
}

bool PhMovingMeshComponent3d::hasLiveContent() const { return _impl->isBehind; }

// It holds on to nothing while it is not shown.
void PhMovingMeshComponent3d::onActiveInHierarchyChanged(bool active) {
  PhComponent3d::onActiveInHierarchyChanged(active);
  if (active)
    return;
  _impl->reel.release();
  _impl->letGo();
}

void PhMovingMeshComponent3d::onUnload() {
  _impl->reel.release();
  _impl->letGo();
  PhComponent3d::onUnload();
}

PH_REGISTRATION {
  using C = PhMovingMeshComponent3d;
  PhType<C>("MovingMeshComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Moving Mesh")
      .typeMeta(PhMeta::Description,
                "Moves the mesh point by point, as the file of its model has "
                "it: a simulation or a creature worked out in another program.")
      .property("motion", &C::motion, &C::setMotion)
      .meta(PhMeta::Description, "What moves it. It comes with the model.")
      .property("time", &C::time, &C::setTime)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Which moment of it is shown. The animation that comes with the "
            "model moves this.")
      .property("smooth", &C::isSmooth, &C::setSmooth)
      .meta(PhMeta::Description,
            "Goes on between the moments of the file, where they have the same "
            "points. Off, each is shown until the next.")
      .readOnlyProperty("duration", &C::duration)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long the file has it move.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Transient);
}
