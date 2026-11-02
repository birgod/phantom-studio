#include "PhSkinComponent3d.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMeshComponent3d.hpp"
#include "PhMorphTargetsComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhSkin3dResource.hpp"
#include <mutex>
#include <vector>

struct PhSkinComponent3d::Impl {
  PhResourceRef<PhSkin3dResource> skin;
  PhRef<PhNode3d> skeleton;

  std::shared_ptr<PhMesh3dResource> skinned;
  bool valid = false;
  // What the deformed copy was made from: the mesh, and each joint's matrix
  // from the bind pose to where it is, in the mesh node's space.
  std::shared_ptr<const PhMesh3d> source;
  std::vector<Eigen::Matrix4f> palette;

  mutable std::mutex statusMutex;
  std::string status;

  void report(std::string text) {
    std::lock_guard lock(statusMutex);
    status = std::move(text);
  }
  void fail(std::string why) {
    valid = false;
    source.reset();
    report(std::move(why));
  }
};

PhSkinComponent3d::PhSkinComponent3d() : _impl(std::make_unique<Impl>()) {}

PhSkinComponent3d::~PhSkinComponent3d() = default;

PhSharedRef<PhSkin3dResource> PhSkinComponent3d::getSkin() const {
  return _impl->skin.shared();
}

void PhSkinComponent3d::setSkin(PhSharedRef<PhSkin3dResource> skin) {
  if (_impl->skin.get() == skin.get())
    return;
  _impl->skin.set(skin.shared());
  if (isLoaded())
    _impl->skin.setActive(true);
  _impl->valid = false;
  notifyPropertyChanged("skin");
}

PhRef<PhNode3d> PhSkinComponent3d::getSkeleton() const {
  return _impl->skeleton;
}

void PhSkinComponent3d::setSkeleton(PhRef<PhNode3d> skeleton) {
  _impl->skeleton = std::move(skeleton);
  _impl->valid = false;
  notifyPropertyChanged("skeleton");
}

PhMesh3dResource *PhSkinComponent3d::getSkinnedMesh() const {
  return _impl->valid ? _impl->skinned.get() : nullptr;
}

std::string PhSkinComponent3d::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}

void PhSkinComponent3d::deform() {
  Impl &impl = *_impl;
  PhNode3d *node = getNode();
  auto *meshComponent =
      node ? node->getComponent<PhMeshComponent3d>() : nullptr;
  PhMesh3dResource *resource =
      meshComponent ? meshComponent->getMesh().get() : nullptr;
  if (!resource)
    return impl.fail("No mesh to bend: add a Mesh beside it.");
  // Blend shapes first: they are offsets of the mesh as it was bound.
  std::shared_ptr<const PhMesh3d> source = resource->getMesh();
  if (auto *morphs = node->getComponent<PhMorphTargetsComponent3d>();
      morphs && morphs->isEnabled()) {
    morphs->morph();
    if (PhMesh3dResource *moved = morphs->getMorphedMesh())
      source = moved->getMesh();
  }
  if (!source->isSkinned())
    return impl.fail("The mesh has no influences: it is not a skinned mesh.");
  const PhSkin3dResource *skin = impl.skin.get();
  if (!skin)
    return impl.fail("Choose the skin.");
  const PhNode3d *skeleton = impl.skeleton.get();
  if (!skeleton)
    return impl.fail(
        "Choose the skeleton: the node the skin's joints are under.");

  // Each joint's matrix from where it was bound to where it is, brought into
  // this node's space -- the space the mesh is drawn in. The skeleton's own
  // placement cancels out: the bind matrices are in its space, as is the mesh.
  const Eigen::Matrix4f toMesh = node->getWorldMatrix().inverse().toEigen();
  std::vector<Eigen::Matrix4f> palette;
  palette.reserve(skin->joints().size());
  for (const auto &joint : skin->joints()) {
    const PhNode3d *at = skeleton->findByPath(joint.path);
    if (!at)
      return impl.fail("No joint \"" + joint.path + "\" under the skeleton.");
    palette.push_back(toMesh * at->getWorldMatrix().toEigen() *
                      joint.inverseBind.toEigen());
  }
  if (impl.valid && impl.source == source && impl.palette == palette)
    return;

  const uint32_t count = source->getVertexCount();
  const auto *in = reinterpret_cast<const PhMesh3d::Vertex *>(
      source->getVertexData().data());
  const auto &influences = source->getInfluences();
  std::vector<PhMesh3d::Vertex> out(in, in + count);
  for (uint32_t i = 0; i < count; ++i) {
    const PhMesh3d::Influence &influence = influences[i];
    Eigen::Matrix4f blend = Eigen::Matrix4f::Zero();
    float total = 0.0f;
    for (int k = 0; k < 4; ++k) {
      const float weight = influence.weights[k];
      if (weight <= 0.0f || influence.joints[k] >= palette.size())
        continue;
      blend += weight * palette[influence.joints[k]];
      total += weight;
    }
    if (total <= 0.0f)
      continue; // follows no joint: stays as authored
    blend /= total;
    const Eigen::Vector4f p =
        blend * Eigen::Vector4f(in[i].position.x(), in[i].position.y(),
                                in[i].position.z(), 1.0f);
    out[i].position = PhVector3f(p.x(), p.y(), p.z());
    Eigen::Vector3f n = blend.topLeftCorner<3, 3>() * in[i].normal.toEigen();
    if (n.squaredNorm() > 1e-20f)
      n.normalize();
    out[i].normal = PhVector3f(n);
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
  if (!impl.skinned)
    impl.skinned = std::make_shared<PhMesh3dResource>();
  impl.skinned->setMesh(std::move(mesh));
  // Uploaded here, outside any render pass, rather than at the first draw.
  impl.skinned->prepareGpuResources();

  impl.source = source;
  impl.palette = std::move(palette);
  if (!impl.valid)
    impl.report("Bent by " + std::to_string(skin->joints().size()) +
                " joints.");
  impl.valid = true;
}

void PhSkinComponent3d::onLoad() {
  PhComponent3d::onLoad();
  _impl->skin.setActive(true);
}

void PhSkinComponent3d::onUnload() {
  _impl->skin.setActive(false);
  _impl->valid = false;
  PhComponent3d::onUnload();
}

PH_REGISTRATION {
  PhType<PhSkinComponent3d>("SkinComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Geometry")
      .type_meta(PhMeta::RequiresComponents, "MeshComponent3d")
      .type_meta(PhMeta::Unique, true)
      .property("skin", &PhSkinComponent3d::getSkin,
                &PhSkinComponent3d::setSkin)
      .meta(PhMeta::Description,
            "The joints that bend the mesh and where each was when it was "
            "bound: a model's skin, made when it is imported.")
      .property("skeleton", &PhSkinComponent3d::getSkeleton,
                &PhSkinComponent3d::setSkeleton)
      .meta(PhMeta::Description,
            "The node the skin's joints are found under, by their paths: the "
            "model's root.")
      .readonly_property("status", &PhSkinComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
