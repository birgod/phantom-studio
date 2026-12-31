#include "scene/3d/components/PhSkinComponent3d.hpp"

#include "PhEngine.hpp"
#include "core/PhObjectRegistry.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSkin3dResource.hpp"
#include "scene/3d/PhMeshBends3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMorphTargetsComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhTreeChanges.hpp"

#include <algorithm>
#include <bit>
#include <span>
#include <vector>

namespace {

// A joint's matrix taken apart into a turn and a move (a unit dual
// quaternion) and what is left, its scale.
struct Dual {
  Eigen::Quaternionf real;
  Eigen::Quaternionf dual;
  Eigen::Matrix3f scale;
};

Dual dualOf(const Eigen::Matrix4f &m) {
  const Eigen::Matrix3f a = m.topLeftCorner<3, 3>();
  Eigen::Matrix3f r = a;
  for (int c = 0; c < 3; ++c)
    if (r.col(c).squaredNorm() > 1e-20f)
      r.col(c).normalize();
  Eigen::Quaternionf q(r);
  q.normalize();
  const Eigen::Vector3f t = m.topRightCorner<3, 1>();
  const Eigen::Quaternionf d =
      Eigen::Quaternionf(0.0f, 0.5f * t.x(), 0.5f * t.y(), 0.5f * t.z()) * q;
  return {q, d, q.toRotationMatrix().transpose() * a};
}

// The source bent by the joints, on the CPU: the reference the GPU path
// follows (skinning.comp.hlsl), and what is drawn without one.
std::shared_ptr<PhMesh3d> bendOnCpu(const PhMesh3d &source,
                                    const std::vector<Eigen::Matrix4f> &palette,
                                    PhSkinMethod method) {
  std::vector<Dual> duals;
  if (method == PhSkinMethod::DualQuaternion)
    for (const Eigen::Matrix4f &m : palette)
      duals.push_back(dualOf(m));

  const uint32_t count = source.vertexCount();
  const auto *in =
      reinterpret_cast<const PhMesh3d::Vertex *>(source.vertexData().data());
  const auto &influences = source.influences();
  std::vector<PhMesh3d::Vertex> out(in, in + count);
  for (uint32_t i = 0; i < count; ++i) {
    const PhMesh3d::Influence &influence = influences[i];
    if (!duals.empty()) {
      Eigen::Vector4f real = Eigen::Vector4f::Zero();
      Eigen::Vector4f dual = Eigen::Vector4f::Zero();
      Eigen::Matrix3f scale = Eigen::Matrix3f::Zero();
      float total = 0.0f;
      const Eigen::Quaternionf *pivot = nullptr;
      for (int k = 0; k < 4; ++k) {
        const float weight = influence.weights[k];
        if (weight <= 0.0f || influence.joints[k] >= duals.size())
          continue;
        const Dual &joint = duals[influence.joints[k]];
        if (!pivot)
          pivot = &joint.real;
        // The same turn either way round: all on the side of the first.
        const float side = pivot->dot(joint.real) < 0.0f ? -weight : weight;
        real += side * joint.real.coeffs();
        dual += side * joint.dual.coeffs();
        scale += weight * joint.scale;
        total += weight;
      }
      if (total <= 0.0f || real.squaredNorm() < 1e-20f)
        continue; // follows no joint: stays as authored
      scale /= total;
      const float length = real.norm();
      const Eigen::Quaternionf q(Eigen::Vector4f(real / length));
      const Eigen::Quaternionf d(Eigen::Vector4f(dual / length));
      const Eigen::Vector3f t = 2.0f * (d * q.conjugate()).vec();
      const Eigen::Vector3f p = q * (scale * in[i].position.toEigen()) + t;
      out[i].position = PhVector3f(p);
      Eigen::Vector3f n =
          q * (scale.inverse().transpose() * in[i].normal.toEigen());
      if (n.squaredNorm() > 1e-20f)
        n.normalize();
      out[i].normal = PhVector3f(n);
      continue;
    }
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
  mesh->setTopology(source.topology());
  mesh->setVertexData(PhByteArray(reinterpret_cast<const uint8_t *>(out.data()),
                                  out.size() * sizeof(PhMesh3d::Vertex)),
                      count);
  if (source.indexCount() > 0)
    mesh->setIndexData(source.indexData(), source.indexCount());
  for (const auto &subMesh : source.subMeshes())
    mesh->addSubMesh(subMesh);
  mesh->setSecondTexCoords(source.secondTexCoords());
  return mesh;
}

// Room on the GPU for what a shader reads.
std::shared_ptr<PhGpuBuffer> storageBuffer(PhGpuDevice &device, size_t size) {
  std::shared_ptr<PhGpuBuffer> buffer = device.newBuffer();
  if (!buffer)
    return nullptr;
  buffer->setType(PhGpuBufferType::Storage);
  buffer->setUsage(PhGpuBufferUsage::Static);
  buffer->setSize(static_cast<uint32_t>(size));
  return buffer->create() ? buffer : nullptr;
}

template <typename T>
std::span<const uint8_t> bytesOf(const T *data, size_t n) {
  return {reinterpret_cast<const uint8_t *>(data), n * sizeof(T)};
}
std::span<const uint8_t> verticesOf(const PhMesh3d &mesh) {
  return bytesOf(mesh.vertexData().data(), mesh.vertexData().size());
}

PhMeshBends3d::Joint jointOf(const Eigen::Matrix4f &m) {
  const Dual d = dualOf(m);
  PhMeshBends3d::Joint joint{};
  std::copy_n(m.data(), 16, joint.matrix);
  std::copy_n(d.real.coeffs().data(), 4, joint.real);
  std::copy_n(d.dual.coeffs().data(), 4, joint.dual);
  for (int c = 0; c < 3; ++c)
    std::copy_n(d.scale.col(c).data(), 3, joint.scale + c * 4);
  return joint;
}

} // namespace

struct PhSkinComponent3d::Impl {
  PhRef<PhSkin3dResource> skin;
  PhRef<PhNode3d> skeleton;
  PhSkinMethod method = PhSkinMethod::Linear;
  bool gpu = true;

  // The skin's joints, as long as the tree they are in and the names in it are
  // those they were found by.
  struct Joints {
    uint64_t scene = 0, skeleton = 0, skin = 0; // PhObject::serial
    uint64_t skinVersion = 0;
    uint64_t tree = 0;    // PhTreeChanges::now
    uint64_t namings = 0; // PhObjectRegistry::namings
    bool operator==(const Joints &) const = default;
  } foundBy;
  std::vector<const PhNode3d *> joints;
  // Null, or the path of the one that is missing.
  const std::string *find(const PhSkin3dResource &skin,
                          const PhNode3d &skeleton);

  bool valid = false;
  // What the bend was made from: the mesh, and each joint's matrix from the
  // bind pose to where it is, in the mesh node's space.
  std::shared_ptr<const PhMesh3d> source;
  std::vector<Eigen::Matrix4f> palette;

  // The bend on the CPU: what is drawn without the GPU path, and what is
  // read where the mesh is read on the CPU (picking) -- with the GPU path,
  // made only when asked for.
  std::shared_ptr<PhMesh3dResource> skinned;
  bool cpuCurrent = false;

  // The GPU path: the drawn mesh, whose vertices the shader writes, and what
  // that reads -- the influences of the mesh it was bound with, and its
  // vertices as the blend shapes have them (sent again when those move them).
  struct Gpu {
    std::shared_ptr<PhMesh3dResource> mesh;
    std::shared_ptr<PhGpuBuffer> vertices, influences;
    std::shared_ptr<const PhMesh3d> madeOf; // before the blend shapes
    std::shared_ptr<const PhMesh3d> uploaded;
    bool current = false;
  } gpuState;
  PhStatus status;

  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
  void fail(PhDiagnostic why) {
    valid = false;
    source.reset();
    report(std::move(why));
  }
  bool bendOnGpu(PhMeshBends3d &bends,
                 const std::shared_ptr<const PhMesh3d> &bound);
};

const std::string *PhSkinComponent3d::Impl::find(const PhSkin3dResource &skin,
                                                 const PhNode3d &skeleton) {
  Joints by;
  if (const PhScene *scene = skeleton.scene())
    by = {.scene = scene->serial(),
          .skeleton = skeleton.serial(),
          .skin = skin.serial(),
          .skinVersion = skin.version(),
          .tree = scene->treeChanges().now(),
          .namings = PhObjectRegistry::namings()};
  if (by.scene && by == foundBy)
    return nullptr;
  foundBy = {};
  joints.clear();
  for (const auto &joint : skin.joints()) {
    joints.push_back(skeleton.findByPath(joint.path));
    if (!joints.back())
      return &joint.path;
  }
  foundBy = by;
  return nullptr;
}

bool PhSkinComponent3d::Impl::bendOnGpu(
    PhMeshBends3d &bends, const std::shared_ptr<const PhMesh3d> &bound) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = server ? server->device() : nullptr;
  const uint32_t count = source->vertexCount();
  if (!device || count == 0)
    return false;

  Gpu &g = gpuState;
  if (g.madeOf != bound || !g.mesh || g.mesh->mesh()->vertexCount() != count) {
    g = {};
    auto mesh = std::make_shared<PhMesh3dResource>();
    mesh->setGpuWritable(true);
    mesh->setMesh(std::make_shared<PhMesh3d>(*source));
    mesh->prepareGpuResources();
    std::vector<uint32_t> packed;
    packed.reserve(static_cast<size_t>(count) * 6);
    for (const PhMesh3d::Influence &influence : source->influences()) {
      packed.push_back(influence.joints[0] |
                       (uint32_t(influence.joints[1]) << 16));
      packed.push_back(influence.joints[2] |
                       (uint32_t(influence.joints[3]) << 16));
      for (int k = 0; k < 4; ++k)
        packed.push_back(std::bit_cast<uint32_t>(influence.weights[k]));
    }
    const auto influences = bytesOf(packed.data(), packed.size());
    g.vertices = storageBuffer(*device, source->vertexData().size());
    g.influences = storageBuffer(*device, influences.size());
    if (!mesh->vertexBuffer() || !g.vertices || !g.influences ||
        !bends.upload(g.influences, influences)) {
      g = {};
      return false;
    }
    g.mesh = std::move(mesh);
    g.madeOf = bound;
  }
  if (g.uploaded != source) {
    if (!bends.upload(g.vertices, verticesOf(*source)))
      return false;
    g.uploaded = source;
  }

  std::vector<PhMeshBends3d::Joint> joints(palette.size());
  std::ranges::transform(palette, joints.begin(), jointOf);
  if (!bends.bend({.vertices = g.vertices,
                   .influences = g.influences,
                   .into = g.mesh->view(),
                   .vertexCount = count,
                   .byDualQuaternions = method == PhSkinMethod::DualQuaternion},
                  joints))
    return false;

  // Where the bent mesh can be, for what culls and fits shadows without
  // reading it back: the source's bounds as each joint carries them -- every
  // bent vertex is a blend of those.
  const PhAABB &rest = source->localBounds();
  PhAABB bounds;
  if (rest.isValid())
    for (const Eigen::Matrix4f &m : palette)
      for (int corner = 0; corner < 8; ++corner) {
        const Eigen::Vector4f p((corner & 1) ? rest.max.x() : rest.min.x(),
                                (corner & 2) ? rest.max.y() : rest.min.y(),
                                (corner & 4) ? rest.max.z() : rest.min.z(),
                                1.0f);
        const Eigen::Vector4f at = m * p;
        bounds.expand(PhVector3f(at.x(), at.y(), at.z()));
      }
  g.mesh->setLocalBounds(bounds);
  g.mesh->incrementVersion();
  g.current = true;
  return true;
}

PhSkinComponent3d::PhSkinComponent3d() : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhSkinComponent3d::~PhSkinComponent3d() = default;

PhRef<PhSkin3dResource> PhSkinComponent3d::skin() const {
  return _impl->skin.shared();
}

void PhSkinComponent3d::setSkin(PhRef<PhSkin3dResource> skin) {
  if (_impl->skin.get() == skin.get())
    return;
  _impl->skin = skin.shared();
  _impl->valid = false;
  notifyPropertyChanged("skin");
}

PhRef<PhNode3d> PhSkinComponent3d::skeleton() const { return _impl->skeleton; }

void PhSkinComponent3d::setSkeleton(PhRef<PhNode3d> skeleton) {
  _impl->skeleton = std::move(skeleton);
  _impl->valid = false;
  notifyPropertyChanged("skeleton");
}

PhMesh3dResource *PhSkinComponent3d::skinnedMesh() const {
  Impl &impl = *_impl;
  if (!impl.valid)
    return nullptr;
  if (!impl.cpuCurrent && impl.source) {
    // Bent on the GPU only: made here, for whoever reads it on the CPU.
    if (!impl.skinned)
      impl.skinned = std::make_shared<PhMesh3dResource>();
    impl.skinned->setMesh(bendOnCpu(*impl.source, impl.palette, impl.method));
    impl.cpuCurrent = true;
  }
  return impl.skinned.get();
}

PhMesh3dResource *PhSkinComponent3d::gpuSkinnedMesh() const {
  return _impl->valid && _impl->gpuState.current ? _impl->gpuState.mesh.get()
                                                 : nullptr;
}

PhDiagnostic PhSkinComponent3d::status() const { return _impl->status.get(); }

void PhSkinComponent3d::deform() {
  Impl &impl = *_impl;
  PhNode3d *owner = node();
  auto *meshComponent =
      owner ? owner->getComponent<PhMeshComponent3d>() : nullptr;
  PhMesh3dResource *resource =
      meshComponent ? meshComponent->mesh().get() : nullptr;
  if (!resource)
    return impl.fail(
        PhDiagnostic::error("No mesh to bend: add a Mesh beside it."));
  // Blend shapes first: they are offsets of the mesh as it was bound.
  const std::shared_ptr<const PhMesh3d> bound = resource->mesh();
  std::shared_ptr<const PhMesh3d> source = bound;
  if (auto *morphs = owner->getComponent<PhMorphTargetsComponent3d>();
      morphs && morphs->isEnabled()) {
    morphs->morph();
    if (PhMesh3dResource *moved = morphs->morphedMesh())
      source = moved->mesh();
  }
  if (!source->isSkinned())
    return impl.fail(PhDiagnostic::error(
        "The mesh has no influences: it is not a skinned mesh."));
  const PhSkin3dResource *skin = impl.skin.get();
  if (!skin)
    return impl.fail(PhDiagnostic::info("Choose the skin."));
  const PhNode3d *skeleton = impl.skeleton.get();
  if (!skeleton)
    return impl.fail(PhDiagnostic::info(
        "Choose the skeleton: the node the skin's joints are under."));

  // Each joint's matrix from where it was bound to where it is, brought into
  // this node's space -- the space the mesh is drawn in. The skeleton's own
  // placement cancels out: the bind matrices are in its space, as is the mesh.
  const Eigen::Matrix4f toMesh = owner->worldMatrix().inverse().toEigen();
  std::vector<Eigen::Matrix4f> palette;
  if (const std::string *missing = impl.find(*skin, *skeleton))
    return impl.fail(PhDiagnostic::error("No joint \"" + *missing +
                                         "\" under the skeleton."));
  palette.reserve(impl.joints.size());
  for (size_t i = 0; i < impl.joints.size(); ++i)
    palette.push_back(toMesh * impl.joints[i]->worldMatrix().toEigen() *
                      skin->joints()[i].inverseBind.toEigen());
  if (impl.valid && impl.source == source && impl.palette == palette)
    return;
  const bool wasValid = impl.valid;
  impl.source = source;
  impl.palette = std::move(palette);
  impl.cpuCurrent = false;
  impl.gpuState.current = false;
  impl.valid = true;

  // On the GPU where there is one; else here, uploaded now -- outside any
  // render pass, rather than at the first draw.
  bool onGpu = false;
  if (impl.gpu) {
    if (const auto *scene = dynamic_cast<const PhScene3d *>(owner->scene())) {
      onGpu = impl.bendOnGpu(scene->meshBends(), bound);
    } else {
      PhMeshBends3d own;
      onGpu = impl.bendOnGpu(own, bound);
      own.send();
    }
  }
  if (!onGpu) {
    if (!impl.skinned)
      impl.skinned = std::make_shared<PhMesh3dResource>();
    impl.skinned->setMesh(bendOnCpu(*source, impl.palette, impl.method));
    impl.skinned->prepareGpuResources();
    impl.cpuCurrent = true;
  }
  if (!wasValid)
    impl.report(PhDiagnostic::ok(
        std::string("Bent ") + (onGpu ? "on the GPU" : "on the CPU") + " by " +
        std::to_string(skin->joints().size()) + " joints."));
}

void PhSkinComponent3d::onLoad() { PhComponent3d::onLoad(); }

void PhSkinComponent3d::onUnload() {
  _impl->valid = false;
  PhComponent3d::onUnload();
}

PhSkinMethod PhSkinComponent3d::method() const { return _impl->method; }
void PhSkinComponent3d::setMethod(PhSkinMethod method) {
  if (_impl->method == method)
    return;
  _impl->method = method;
  _impl->valid = false;
  notifyPropertyChanged("method");
}

bool PhSkinComponent3d::gpu() const { return _impl->gpu; }
void PhSkinComponent3d::setGpu(bool gpu) {
  if (_impl->gpu == gpu)
    return;
  _impl->gpu = gpu;
  _impl->valid = false;
  notifyPropertyChanged("gpu");
}

PH_REGISTRATION {
  PhEnum<PhSkinMethod>("SkinMethod")
      .module("Scene3d")
      .value("Linear", PhSkinMethod::Linear)
      .value("DualQuaternion", PhSkinMethod::DualQuaternion);

  PhType<PhSkinComponent3d>("SkinComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .property("skin", &PhSkinComponent3d::skin, &PhSkinComponent3d::setSkin)
      .meta(PhMeta::Description,
            "The joints that bend the mesh and where each was when it was "
            "bound: a model's skin, made when it is imported.")
      .property("skeleton", &PhSkinComponent3d::skeleton,
                &PhSkinComponent3d::setSkeleton)
      .meta(PhMeta::Description,
            "The node the skin's joints are found under, by their paths: the "
            "model's root.")
      .property("method", &PhSkinComponent3d::method,
                &PhSkinComponent3d::setMethod)
      .meta(
          PhMeta::Description,
          "How a vertex follows its joints. Linear: their matrices blended -- "
          "a joint twisted far pinches the skin. DualQuaternion: their turns "
          "blended, so the skin keeps its volume as it twists and bends.")
      .property("gpu", &PhSkinComponent3d::gpu, &PhSkinComponent3d::setGpu)
      .meta(PhMeta::Description,
            "Bend on the GPU (a compute shader) where there is one; off, or "
            "with none, on the CPU. What reads the mesh on the CPU (picking) "
            "gets it bent there either way, when it asks.")
      .readOnlyProperty("status", &PhSkinComponent3d::status)
      .meta(PhMeta::Transient);
}
