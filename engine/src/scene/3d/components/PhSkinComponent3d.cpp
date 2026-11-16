#include "scene/3d/components/PhSkinComponent3d.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSkin3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMorphTargetsComponent3d.hpp"

#include <array>
#include <cstring>
#include <mutex>
#include <vector>

namespace {

static_assert(sizeof(PhMesh3d::Vertex) == 48,
              "skinning.comp.hlsl reads vertices 48 bytes apart");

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

  const uint32_t count = source.getVertexCount();
  const auto *in =
      reinterpret_cast<const PhMesh3d::Vertex *>(source.getVertexData().data());
  const auto &influences = source.getInfluences();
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
  mesh->setTopology(source.getTopology());
  mesh->setVertexData(PhByteArray(reinterpret_cast<const uint8_t *>(out.data()),
                                  out.size() * sizeof(PhMesh3d::Vertex)),
                      count);
  if (source.getIndexCount() > 0)
    mesh->setIndexData(source.getIndexData(), source.getIndexCount());
  for (const auto &subMesh : source.getSubMeshes())
    mesh->addSubMesh(subMesh);
  return mesh;
}

// The skinning shader, made once per device; null where it cannot be (no
// compute on the device, the shader missing). Dropped when the device is torn
// down, while it can still destroy it.
PhGpuComputePipeline *skinningPipeline(PhGpuServer &server,
                                       PhGpuDevice &device) {
  struct Cache {
    std::mutex mutex;
    void *madeOn = nullptr;
    PhGpuServer *teardownServer = nullptr;
    std::unique_ptr<PhGpuComputePipeline> pipeline;
    bool failed = false;
  };
  static Cache cache;
  std::lock_guard lock(cache.mutex);
  if (cache.teardownServer != &server) {
    cache.teardownServer = &server;
    server.addDeviceTeardownHandler([] {
      std::lock_guard lock(cache.mutex);
      cache.pipeline.reset();
      cache.madeOn = nullptr;
      cache.teardownServer = nullptr;
      cache.failed = false;
    });
  }
  if (cache.madeOn != device.nativeDevice()) {
    cache.madeOn = device.nativeDevice();
    cache.pipeline.reset();
    cache.failed = false;
  }
  if (!cache.pipeline && !cache.failed) {
    cache.pipeline = device.newComputePipeline();
    PhGpuComputePipeline::Desc desc;
    desc.path = "exe://shader/skinning.comp.spv";
    desc.readOnlyStorageBuffers = 3;
    desc.readWriteStorageBuffers = 1;
    desc.uniformBuffers = 1;
    desc.threadsX = 64;
    if (!cache.pipeline || !cache.pipeline->create(desc)) {
      cache.pipeline.reset();
      cache.failed = true;
    }
  }
  return cache.pipeline.get();
}

std::unique_ptr<PhGpuBuffer> storageBuffer(PhGpuDevice &device,
                                           const PhByteArray &data,
                                           PhGpuBufferUsage usage) {
  auto buffer = device.newBuffer();
  if (!buffer)
    return nullptr;
  buffer->setType(PhGpuBufferType::Storage);
  buffer->setUsage(usage);
  buffer->setSize(static_cast<uint32_t>(data.size()));
  if (!buffer->create() || !buffer->update(data))
    return nullptr;
  return buffer;
}

} // namespace

struct PhSkinComponent3d::Impl {
  PhRef<PhSkin3dResource> skin;
  PhRef<PhNode3d> skeleton;
  PhSkinMethod method = PhSkinMethod::Linear;
  bool gpu = true;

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

  // The GPU path: the drawn mesh, whose vertices the dispatch writes, and
  // what it reads -- the source's vertices and influences (uploaded when the
  // source changes) and the joints (each bend).
  struct Gpu {
    std::shared_ptr<PhMesh3dResource> mesh;
    std::unique_ptr<PhGpuBuffer> vertices, influences, joints;
    std::shared_ptr<const PhMesh3d> uploaded;
    size_t jointCount = 0;
    bool current = false;
  } gpuState;
  PhStatus status;

  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
  void fail(PhDiagnostic why) {
    valid = false;
    source.reset();
    report(std::move(why));
  }
  bool bendOnGpu();
};

bool PhSkinComponent3d::Impl::bendOnGpu() {
  auto *server = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = server ? server->getDevice() : nullptr;
  PhGpuComputePipeline *pipeline =
      device ? skinningPipeline(*server, *device) : nullptr;
  if (!pipeline)
    return false;
  const uint32_t count = source->getVertexCount();
  if (count == 0)
    return false;

  Gpu &g = gpuState;
  if (g.uploaded != source || !g.mesh) {
    g = {};
    auto mesh = std::make_shared<PhMesh3dResource>();
    mesh->setGpuWritable(true);
    mesh->setMesh(std::make_shared<PhMesh3d>(*source));
    mesh->prepareGpuResources();
    std::vector<uint32_t> packed;
    packed.reserve(static_cast<size_t>(count) * 6);
    for (const PhMesh3d::Influence &influence : source->getInfluences()) {
      packed.push_back(influence.joints[0] |
                       (uint32_t(influence.joints[1]) << 16));
      packed.push_back(influence.joints[2] |
                       (uint32_t(influence.joints[3]) << 16));
      for (int k = 0; k < 4; ++k) {
        uint32_t bits;
        const float weight = influence.weights[k];
        std::memcpy(&bits, &weight, sizeof bits);
        packed.push_back(bits);
      }
    }
    g.vertices = storageBuffer(*device, source->getVertexData(),
                               PhGpuBufferUsage::Static);
    g.influences = storageBuffer(
        *device,
        PhByteArray(reinterpret_cast<const uint8_t *>(packed.data()),
                    packed.size() * sizeof(uint32_t)),
        PhGpuBufferUsage::Static);
    if (!mesh->getVertexBuffer() || !g.vertices || !g.influences) {
      g = {};
      return false;
    }
    g.mesh = std::move(mesh);
    g.uploaded = source;
  }

  // The joints: matrix, dual quaternion and scale, 144 bytes each.
  std::vector<float> records;
  records.reserve(palette.size() * 36);
  for (const Eigen::Matrix4f &m : palette) {
    records.insert(records.end(), m.data(), m.data() + 16);
    const Dual d = dualOf(m);
    records.insert(records.end(), d.real.coeffs().data(),
                   d.real.coeffs().data() + 4);
    records.insert(records.end(), d.dual.coeffs().data(),
                   d.dual.coeffs().data() + 4);
    for (int c = 0; c < 3; ++c) {
      records.insert(records.end(), d.scale.col(c).data(),
                     d.scale.col(c).data() + 3);
      records.push_back(0.0f);
    }
  }
  const PhByteArray jointBytes(
      reinterpret_cast<const uint8_t *>(records.data()),
      records.size() * sizeof(float));
  if (!g.joints || g.jointCount != palette.size()) {
    g.joints = storageBuffer(*device, jointBytes, PhGpuBufferUsage::Stream);
    g.jointCount = palette.size();
  } else if (!g.joints->update(jointBytes)) {
    g.joints.reset();
  }
  if (!g.joints)
    return false;

  // One dispatch. ⚠️ Not locked here: the content phase already runs under the
  // render lock (PhSceneRuntime takes it around updateContent), and the lock is
  // not recursive -- taking it again froze every scene with a skin on open.
  {
    auto commands = device->acquireCommandBuffer();
    PhGpuBuffer *written = g.mesh->getVertexBuffer();
    if (!commands || !written)
      return false;
    PhGpuBuffer *const out[] = {written};
    if (!commands->beginComputePass(out))
      return false;
    commands->bindComputePipeline(*pipeline);
    PhGpuBuffer *const read[] = {g.vertices.get(), g.influences.get(),
                                 g.joints.get()};
    commands->bindComputeStorageBuffers(0, read);
    const uint32_t params[4] = {
        count, method == PhSkinMethod::DualQuaternion ? 1u : 0u,
        static_cast<uint32_t>(palette.size()), 0u};
    commands->pushComputeUniformData(
        0,
        PhByteArray(reinterpret_cast<const uint8_t *>(params), sizeof params));
    commands->dispatch((count + 63) / 64);
    commands->endComputePass();
    if (!commands->submit(false))
      return false;
  }

  // Where the bent mesh can be, for what culls and fits shadows without
  // reading it back: the source's bounds as each joint carries them -- every
  // bent vertex is a blend of those.
  const PhAABB &rest = source->getLocalBounds();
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
  g.current = true;
  return true;
}

PhSkinComponent3d::PhSkinComponent3d() : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhSkinComponent3d::~PhSkinComponent3d() = default;

PhRef<PhSkin3dResource> PhSkinComponent3d::getSkin() const {
  return _impl->skin.shared();
}

void PhSkinComponent3d::setSkin(PhRef<PhSkin3dResource> skin) {
  if (_impl->skin.get() == skin.get())
    return;
  _impl->skin = skin.shared();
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

PhMesh3dResource *PhSkinComponent3d::getGpuSkinnedMesh() const {
  return _impl->valid && _impl->gpuState.current ? _impl->gpuState.mesh.get()
                                                 : nullptr;
}

PhDiagnostic PhSkinComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhSkinComponent3d::deform() {
  Impl &impl = *_impl;
  PhNode3d *node = getNode();
  auto *meshComponent =
      node ? node->getComponent<PhMeshComponent3d>() : nullptr;
  PhMesh3dResource *resource =
      meshComponent ? meshComponent->getMesh().get() : nullptr;
  if (!resource)
    return impl.fail(
        PhDiagnostic::error("No mesh to bend: add a Mesh beside it."));
  // Blend shapes first: they are offsets of the mesh as it was bound.
  std::shared_ptr<const PhMesh3d> source = resource->getMesh();
  if (auto *morphs = node->getComponent<PhMorphTargetsComponent3d>();
      morphs && morphs->isEnabled()) {
    morphs->morph();
    if (PhMesh3dResource *moved = morphs->getMorphedMesh())
      source = moved->getMesh();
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
  const Eigen::Matrix4f toMesh = node->getWorldMatrix().inverse().toEigen();
  std::vector<Eigen::Matrix4f> palette;
  palette.reserve(skin->joints().size());
  for (const auto &joint : skin->joints()) {
    const PhNode3d *at = skeleton->findByPath(joint.path);
    if (!at)
      return impl.fail(PhDiagnostic::error("No joint \"" + joint.path +
                                           "\" under the skeleton."));
    palette.push_back(toMesh * at->getWorldMatrix().toEigen() *
                      joint.inverseBind.toEigen());
  }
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
  const bool onGpu = impl.gpu && impl.bendOnGpu();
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

PhSkinMethod PhSkinComponent3d::getMethod() const { return _impl->method; }
void PhSkinComponent3d::setMethod(PhSkinMethod method) {
  if (_impl->method == method)
    return;
  _impl->method = method;
  _impl->valid = false;
  notifyPropertyChanged("method");
}

bool PhSkinComponent3d::getGpu() const { return _impl->gpu; }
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
      .property("method", &PhSkinComponent3d::getMethod,
                &PhSkinComponent3d::setMethod)
      .meta(
          PhMeta::Description,
          "How a vertex follows its joints. Linear: their matrices blended -- "
          "a joint twisted far pinches the skin. DualQuaternion: their turns "
          "blended, so the skin keeps its volume as it twists and bends.")
      .property("gpu", &PhSkinComponent3d::getGpu, &PhSkinComponent3d::setGpu)
      .meta(PhMeta::Description,
            "Bend on the GPU (a compute shader) where there is one; off, or "
            "with none, on the CPU. What reads the mesh on the CPU (picking) "
            "gets it bent there either way, when it asks.")
      .readonly_property("status", &PhSkinComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
