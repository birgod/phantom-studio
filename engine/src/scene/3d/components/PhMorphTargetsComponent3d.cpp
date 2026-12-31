#include "scene/3d/components/PhMorphTargetsComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "scene/3d/PhMeshBends3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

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
  void show(std::shared_ptr<PhMesh3d> mesh, const PhNode3d &on, bool isOther);
};

// To be drawn. The first time all of it is made, as for another mesh than the
// one before; then only its vertices are sent, with what the skins do.
void PhMorphTargetsComponent3d::Impl::show(std::shared_ptr<PhMesh3d> mesh,
                                           const PhNode3d &on, bool isOther) {
  if (!morphed) {
    morphed = std::make_shared<PhMesh3dResource>();
    morphed->setGpuWritable(true);
  }
  // Drawn as the skin bends it, it needs nothing on the GPU itself.
  if (const auto *skin = on.getEnabledComponent<PhSkinComponent3d>();
      skin && skin->gpuSkinnedMesh())
    return morphed->setMesh(std::move(mesh));
  const auto *scene = dynamic_cast<const PhScene3d *>(on.scene());
  if (scene && !isOther && morphed->moveVertices(mesh) &&
      scene->meshBends().upload(morphed->view(), {mesh->vertexData().data(),
                                                  mesh->vertexData().size()}))
    return;
  morphed->setMesh(std::move(mesh));
  // Uploaded here, outside any render pass, rather than at the first draw.
  morphed->prepareGpuResources();
}

PhMorphTargetsComponent3d::PhMorphTargetsComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhMorphTargetsComponent3d::~PhMorphTargetsComponent3d() = default;

namespace {

std::shared_ptr<const PhMesh3d> meshOf(const PhNode3d *node) {
  auto *component = node ? node->getComponent<PhMeshComponent3d>() : nullptr;
  PhMesh3dResource *resource = component ? component->mesh().get() : nullptr;
  return resource ? resource->mesh() : nullptr;
}

} // namespace

std::map<std::string, double> PhMorphTargetsComponent3d::weights() const {
  std::map<std::string, double> out = _impl->weights;
  if (const auto mesh = meshOf(node()))
    for (const auto &target : mesh->morphTargets())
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
  const auto current = weights();
  const auto it = current.find(target);
  return it != current.end() ? it->second : 0.0;
}

void PhMorphTargetsComponent3d::setWeight(const std::string &target,
                                          double weight) {
  _impl->weights[target] = weight;
  _impl->current = false;
  notifyPropertyChanged("weights");
}

PhMesh3dResource *PhMorphTargetsComponent3d::morphedMesh() const {
  return _impl->moved ? _impl->morphed.get() : nullptr;
}

PhDiagnostic PhMorphTargetsComponent3d::status() const {
  return _impl->status.get();
}

void PhMorphTargetsComponent3d::setLiveWeights(
    std::map<std::string, double> weights) {
  _impl->live = std::move(weights);
}

void PhMorphTargetsComponent3d::morph() {
  Impl &impl = *_impl;
  const std::shared_ptr<const PhMesh3d> source = meshOf(node());
  if (!source || source->morphTargets().empty()) {
    impl.moved = false;
    impl.source.reset();
    return impl.report(
        source ? PhDiagnostic::info("The mesh has no morph targets.")
               : PhDiagnostic::error("No mesh to move: add a Mesh beside it."));
  }
  const auto &targets = source->morphTargets();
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
  const bool isOther = impl.source != source;
  impl.source = source;
  impl.applied = weights;
  impl.current = true;

  const uint32_t count = source->vertexCount();
  size_t active = 0;
  for (float w : weights)
    active += w != 0.0f ? 1 : 0;
  if (active == 0) {
    impl.moved = false;
    return impl.report(PhDiagnostic::info(
        std::format("{} targets, all at 0.", targets.size())));
  }

  const auto *in =
      reinterpret_cast<const PhMesh3d::Vertex *>(source->vertexData().data());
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
  mesh->setTopology(source->topology());
  mesh->setVertexData(PhByteArray(reinterpret_cast<const uint8_t *>(out.data()),
                                  out.size() * sizeof(PhMesh3d::Vertex)),
                      count);
  if (source->indexCount() > 0)
    mesh->setIndexData(source->indexData(), source->indexCount());
  for (const auto &subMesh : source->subMeshes())
    mesh->addSubMesh(subMesh);
  // A skin bends this copy: it keeps the influences.
  mesh->setInfluences(source->influences());
  mesh->setSecondTexCoords(source->secondTexCoords());
  impl.show(std::move(mesh), *node(), isOther);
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
      .base<PhComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Morph Targets")
      .property("weights", &PhMorphTargetsComponent3d::weights,
                &PhMorphTargetsComponent3d::setWeights)
      .meta(PhMeta::Description,
            "Each blend shape of the mesh and how far it moves it: 0 not at "
            "all, 1 all the way (further, and below 0, go on past).")
      .method("getWeight", &PhMorphTargetsComponent3d::getWeight)
      .params({"target"})
      .meta(PhMeta::ReadOnly)
      .method("setWeight", &PhMorphTargetsComponent3d::setWeight)
      .params({"target", "weight"})
      .readOnlyProperty("status", &PhMorphTargetsComponent3d::status)
      .meta(PhMeta::Transient);
}
