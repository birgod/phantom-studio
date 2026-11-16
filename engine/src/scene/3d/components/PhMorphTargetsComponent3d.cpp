#include "scene/3d/components/PhMorphTargetsComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"

#include <algorithm>
#include <format>
#include <mutex>

struct PhMorphTargetsComponent3d::Impl {
  std::map<std::string, double> weights; // as set
  std::map<std::string, double> live;    // over them, unsaved

  std::shared_ptr<PhMesh3dResource> morphed;
  bool moved = false; // `morphed` is what is drawn
  std::shared_ptr<const PhMesh3d> source;
  std::vector<float> applied;
  bool current = false;
  PhStatus status;
  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
};

PhMorphTargetsComponent3d::PhMorphTargetsComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhMorphTargetsComponent3d::~PhMorphTargetsComponent3d() = default;

namespace {

std::shared_ptr<const PhMesh3d> meshOf(const PhNode3d *node) {
  auto *component = node ? node->getComponent<PhMeshComponent3d>() : nullptr;
  PhMesh3dResource *resource = component ? component->getMesh().get() : nullptr;
  return resource ? resource->getMesh() : nullptr;
}

} // namespace

std::map<std::string, double> PhMorphTargetsComponent3d::getWeights() const {
  std::map<std::string, double> out = _impl->weights;
  if (const auto mesh = meshOf(getNode()))
    for (const auto &target : mesh->getMorphTargets())
      out.try_emplace(target.name, target.weight);
  return out;
}

void PhMorphTargetsComponent3d::setWeights(
    const std::map<std::string, double> &weights) {
  _impl->weights = weights;
  _impl->current = false;
  notifyPropertyChanged("weights");
}

double PhMorphTargetsComponent3d::getWeight(const std::string &target) const {
  const auto weights = getWeights();
  const auto it = weights.find(target);
  return it != weights.end() ? it->second : 0.0;
}

void PhMorphTargetsComponent3d::setWeight(const std::string &target,
                                          double weight) {
  _impl->weights[target] = weight;
  _impl->current = false;
  notifyPropertyChanged("weights");
}

PhMesh3dResource *PhMorphTargetsComponent3d::getMorphedMesh() const {
  return _impl->moved ? _impl->morphed.get() : nullptr;
}

PhDiagnostic PhMorphTargetsComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhMorphTargetsComponent3d::setLiveWeights(
    std::map<std::string, double> weights) {
  _impl->live = std::move(weights);
}

void PhMorphTargetsComponent3d::morph() {
  Impl &impl = *_impl;
  const std::shared_ptr<const PhMesh3d> source = meshOf(getNode());
  if (!source || source->getMorphTargets().empty()) {
    impl.moved = false;
    impl.source.reset();
    return impl.report(
        source ? PhDiagnostic::info("The mesh has no morph targets.")
               : PhDiagnostic::error("No mesh to move: add a Mesh beside it."));
  }
  const auto &targets = source->getMorphTargets();
  std::vector<float> weights(targets.size());
  for (size_t t = 0; t < targets.size(); ++t) {
    if (const auto live = impl.live.find(targets[t].name);
        live != impl.live.end()) {
      weights[t] = static_cast<float>(live->second);
      continue;
    }
    const auto it = impl.weights.find(targets[t].name);
    weights[t] = it != impl.weights.end() ? static_cast<float>(it->second)
                                          : targets[t].weight;
  }
  if (impl.current && impl.source == source && impl.applied == weights)
    return;
  impl.source = source;
  impl.applied = weights;
  impl.current = true;

  const uint32_t count = source->getVertexCount();
  size_t active = 0;
  for (float w : weights)
    active += w != 0.0f ? 1 : 0;
  if (active == 0) {
    impl.moved = false;
    return impl.report(PhDiagnostic::info(
        std::format("{} targets, all at 0.", targets.size())));
  }

  const auto *in = reinterpret_cast<const PhMesh3d::Vertex *>(
      source->getVertexData().data());
  std::vector<PhMesh3d::Vertex> out(in, in + count);
  for (size_t t = 0; t < targets.size(); ++t) {
    const float w = weights[t];
    if (w == 0.0f)
      continue;
    const auto &target = targets[t];
    const size_t n = std::min<size_t>(count, target.positions.size());
    for (size_t i = 0; i < n; ++i)
      out[i].position = PhVector3f(Eigen::Vector3f(
          out[i].position.toEigen() + w * target.positions[i].toEigen()));
    const size_t m = std::min<size_t>(count, target.normals.size());
    for (size_t i = 0; i < m; ++i)
      out[i].normal = PhVector3f(Eigen::Vector3f(
          out[i].normal.toEigen() + w * target.normals[i].toEigen()));
  }
  for (auto &vertex : out) {
    Eigen::Vector3f n = vertex.normal.toEigen();
    if (n.squaredNorm() > 1e-20f)
      vertex.normal = PhVector3f(Eigen::Vector3f(n.normalized()));
  }

  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setTopology(source->getTopology());
  mesh->setVertexData(PhByteArray(reinterpret_cast<const uint8_t *>(out.data()),
                                  out.size() * sizeof(PhMesh3d::Vertex)),
                      count);
  if (source->getIndexCount() > 0)
    mesh->setIndexData(source->getIndexData(), source->getIndexCount());
  for (const auto &subMesh : source->getSubMeshes())
    mesh->addSubMesh(subMesh);
  // A skin bends this copy: it keeps the influences.
  mesh->setInfluences(source->getInfluences());
  if (!impl.morphed)
    impl.morphed = std::make_shared<PhMesh3dResource>();
  impl.morphed->setMesh(std::move(mesh));
  // Uploaded here, outside any render pass, rather than at the first draw.
  impl.morphed->prepareGpuResources();
  impl.moved = true;
  impl.report(PhDiagnostic::ok(
      std::format("{} of {} targets moving it.", active, targets.size())));
}

void PhMorphTargetsComponent3d::onUnload() {
  _impl->moved = false;
  _impl->current = false;
  PhComponent3d::onUnload();
}

PH_REGISTRATION {
  PhType<PhMorphTargetsComponent3d>("MorphTargetsComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Geometry")
      .type_meta(PhMeta::RequiresComponents, "MeshComponent3d")
      .type_meta(PhMeta::Unique, true)
      .type_meta("label", std::string("Morph Targets"))
      .property("weights", &PhMorphTargetsComponent3d::getWeights,
                &PhMorphTargetsComponent3d::setWeights)
      .meta(PhMeta::Description,
            "Each blend shape of the mesh and how far it moves it: 0 not at "
            "all, 1 all the way (further, and below 0, go on past).")
      .method("getWeight", &PhMorphTargetsComponent3d::getWeight)
      .params({"target"})
      .meta(PhMeta::ReadOnly, true)
      .method("setWeight", &PhMorphTargetsComponent3d::setWeight)
      .params({"target", "weight"})
      .readonly_property("status", &PhMorphTargetsComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
