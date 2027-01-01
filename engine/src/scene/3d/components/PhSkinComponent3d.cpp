#include "scene/3d/components/PhSkinComponent3d.hpp"

#include "PhEngine.hpp"
#include "core/PhBoneWeights.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhShowClock.hpp"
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
#include <atomic>
#include <bit>
#include <chrono>
#include <future>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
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

// The bones of `skin` as lines in the mesh's space: each to those under it, to
// the middle of them where they are several, and the last of a row on as far as
// half the one before it. By the numbers of its joints.
std::vector<PhBoneLine> linesOf(const PhSkin3dResource &skin) {
  const auto &joints = skin.joints();
  std::unordered_map<std::string, size_t> numbers;
  std::vector<Eigen::Vector3f> at(joints.size());
  for (size_t i = 0; i < joints.size(); ++i) {
    numbers.emplace(joints[i].path, i);
    at[i] = joints[i].inverseBind.toEigen().inverse().topRightCorner<3, 1>();
  }
  std::vector<Eigen::Vector3f> ends(joints.size(), Eigen::Vector3f::Zero());
  std::vector<int> under(joints.size());
  std::vector<size_t> above(joints.size(), joints.size());
  for (size_t i = 0; i < joints.size(); ++i) {
    std::string path = joints[i].path;
    for (size_t cut = path.rfind('/'); cut != std::string::npos;
         cut = path.rfind('/')) {
      path.resize(cut);
      if (const auto found = numbers.find(path); found != numbers.end()) {
        above[i] = found->second;
        ends[above[i]] += at[i];
        ++under[above[i]];
        break;
      }
    }
  }
  std::vector<PhBoneLine> lines(joints.size());
  for (size_t i = 0; i < joints.size(); ++i) {
    Eigen::Vector3f end = at[i];
    if (under[i])
      end = ends[i] / static_cast<float>(under[i]);
    else if (above[i] < joints.size())
      end = at[i] + (at[i] - at[above[i]]) * 0.5f;
    lines[i] = {PhVector3f(at[i]), PhVector3f(end)};
  }
  return lines;
}

// The nodes under `skeleton` that are bones.
std::vector<PhNode3d *> bonesUnder(PhNode3d &skeleton) {
  std::vector<PhNode3d *> followed;
  std::unordered_set<const PhNode3d *> known;
  const auto walkSkins = [&](const auto &self, PhNode3d &node) -> void {
    if (const auto *other = node.getComponent<PhSkinComponent3d>();
        other && !other->isBound())
      if (const auto skin = other->skin(); skin && other->skeleton())
        for (const auto &joint : skin->joints())
          if (PhNode3d *at = other->skeleton()->findByPath(joint.path);
              at && known.insert(at).second)
            followed.push_back(at);
    for (PhNode3d *child : node.children())
      self(self, *child);
  };
  walkSkins(walkSkins, skeleton);
  const auto isUnder = [&](const PhNode3d *node) {
    while (node && node != &skeleton)
      node = node->parent();
    return node != nullptr;
  };
  std::erase_if(followed, [&](const PhNode3d *node) {
    return node == &skeleton || !isUnder(node);
  });
  if (!followed.empty())
    return followed;

  const Eigen::Vector3f origin =
      skeleton.worldMatrix().toEigen().topRightCorner<3, 1>();
  std::vector<PhNode3d *> bones;
  float size = 0.0f;
  const auto walk = [&](const auto &self, PhNode3d &node) -> void {
    for (PhNode3d *child : node.children()) {
      if (child->componentCount() > 0)
        continue;
      bones.push_back(child);
      size = std::max(
          size, (child->worldMatrix().toEigen().topRightCorner<3, 1>() - origin)
                    .norm());
      self(self, *child);
    }
  };
  walk(walk, skeleton);
  // What only holds the others is no bone: the armature, a root on the floor.
  std::unordered_set<const PhNode3d *> holds{&skeleton};
  std::erase_if(bones, [&](const PhNode3d *node) {
    const bool isHolder =
        holds.contains(node->parent()) && node->childCount() > 0 &&
        (node->worldMatrix().toEigen().topRightCorner<3, 1>() - origin)
                .norm() <= size * 1e-3f;
    if (isHolder)
      holds.insert(node);
    return isHolder;
  });
  return bones;
}

std::string pathUnder(const PhNode3d &root, const PhNode3d &node) {
  std::string path = node.name();
  for (const PhNode3d *at = node.parent(); at && at != &root; at = at->parent())
    path = at->name() + "/" + path;
  return path;
}

using Influences = std::vector<PhMesh3d::Influence>;

} // namespace

struct PhSkinComponent3d::Impl {
  PhRef<PhSkin3dResource> skin;

  // ── What bind() made ───────────────────────────────────────────────────
  std::vector<std::string> boundJoints;
  std::vector<float> boundAt;
  std::shared_ptr<PhSkin3dResource> bound; // of these two; null without
  struct Work {
    std::shared_ptr<const PhMesh3d> mesh;
    std::shared_ptr<std::atomic<bool>> stop =
        std::make_shared<std::atomic<bool>>(false);
    std::shared_future<std::shared_ptr<const Influences>> result;
    bool isDone() const {
      return result.wait_for(std::chrono::seconds(0)) ==
             std::future_status::ready;
    }
  };
  std::optional<Work> work;
  // A mesh, and the same with the influences on it.
  std::shared_ptr<const PhMesh3d> plain, weighted;

  ~Impl() { dropWork(); }
  void dropWork() {
    // ⚠️ The last of an async's futures waits for it: it is told to stop first.
    if (work)
      *work->stop = true;
    work.reset();
    plain.reset();
    weighted.reset();
  }
  void makeBound();
  void weigh(const std::shared_ptr<const PhMesh3d> &mesh);
  std::shared_ptr<const PhMesh3d>
  weightedOf(const std::shared_ptr<const PhMesh3d> &mesh);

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

  bool saysWeighing = false;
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
                 const std::shared_ptr<const PhMesh3d> &unbent);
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

void PhSkinComponent3d::Impl::makeBound() {
  dropWork();
  bound.reset();
  valid = false;
  gpuState = {}; // with the influences there were
  if (boundJoints.empty() || boundAt.size() != boundJoints.size() * 16)
    return;
  std::vector<PhSkin3dResource::Joint> joints(boundJoints.size());
  for (size_t i = 0; i < joints.size(); ++i) {
    joints[i].path = boundJoints[i];
    joints[i].inverseBind = PhMatrix4f(Eigen::Matrix4f(
        Eigen::Map<const Eigen::Matrix4f>(boundAt.data() + i * 16)));
  }
  bound = std::make_shared<PhSkin3dResource>();
  bound->setJoints(std::move(joints));
}

void PhSkinComponent3d::Impl::weigh(
    const std::shared_ptr<const PhMesh3d> &mesh) {
  if (work && work->mesh == mesh)
    return;
  dropWork();
  work.emplace();
  work->mesh = mesh;
  work->result = std::async(std::launch::async, [mesh, lines = linesOf(*bound),
                                                 stop = work->stop] {
                   return std::make_shared<const Influences>(
                       phBoneWeights(*mesh, lines, stop.get()));
                 }).share();
}

// `mesh`, which may be the one that was weighed with its vertices moved.
std::shared_ptr<const PhMesh3d> PhSkinComponent3d::Impl::weightedOf(
    const std::shared_ptr<const PhMesh3d> &mesh) {
  if (!work || !work->isDone())
    return nullptr;
  if (weighted && plain == mesh)
    return weighted;
  const auto influences = work->result.get();
  if (influences->empty() || influences->size() != mesh->vertexCount())
    return nullptr;
  auto made = std::make_shared<PhMesh3d>(*mesh);
  made->setInfluences(*influences);
  plain = mesh;
  weighted = std::move(made);
  return weighted;
}

bool PhSkinComponent3d::Impl::bendOnGpu(
    PhMeshBends3d &bends, const std::shared_ptr<const PhMesh3d> &unbent) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = server ? server->device() : nullptr;
  const uint32_t count = source->vertexCount();
  if (!device || count == 0)
    return false;

  Gpu &g = gpuState;
  if (g.madeOf != unbent || !g.mesh || g.mesh->mesh()->vertexCount() != count) {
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
    g.madeOf = unbent;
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

std::string PhSkinComponent3d::whyNotBind() const {
  const PhNode3d *owner = node();
  const auto *shape =
      owner ? owner->getComponent<PhMeshComponent3d>() : nullptr;
  if (!shape || !shape->mesh())
    return "No mesh to bend: add a Mesh beside it.";
  PhNode3d *skeleton = _impl->skeleton.get();
  if (!skeleton)
    return "Choose the skeleton: the node that the bones are under.";
  const std::vector<PhNode3d *> bones = bonesUnder(*skeleton);
  if (bones.empty())
    return "No bones under the skeleton.";
  for (const PhNode3d *bone : bones)
    if (std::abs(
            bone->worldMatrix().toEigen().topLeftCorner<3, 3>().determinant()) <
        1e-20f)
      return "The bone \"" + bone->name() + "\" is scaled to nothing.";
  return {};
}

bool PhSkinComponent3d::bind() {
  Impl &impl = *_impl;
  if (std::string why = whyNotBind(); !why.empty()) {
    impl.fail(PhDiagnostic::error(std::move(why)));
    return false;
  }
  const PhNode3d *owner = node();
  const PhNode3d *skeleton = impl.skeleton.get();
  const std::vector<PhNode3d *> bones = bonesUnder(*impl.skeleton.get());
  std::vector<std::string> paths;
  std::vector<float> matrices;
  const Eigen::Matrix4f mesh = owner->worldMatrix().toEigen();
  for (const PhNode3d *bone : bones) {
    const Eigen::Matrix4f at = bone->worldMatrix().toEigen();
    paths.push_back(pathUnder(*skeleton, *bone));
    const Eigen::Matrix4f bind = at.inverse() * mesh;
    matrices.insert(matrices.end(), bind.data(), bind.data() + 16);
  }
  impl.boundJoints = std::move(paths);
  impl.boundAt = std::move(matrices);
  impl.makeBound();
  notifyPropertyChanged("boundJoints");
  notifyPropertyChanged("boundAt");
  return true;
}

void PhSkinComponent3d::unbind() {
  setBoundJoints({});
  setBoundAt({});
}

bool PhSkinComponent3d::isBound() const { return _impl->bound != nullptr; }

const std::vector<std::string> &PhSkinComponent3d::boundJoints() const {
  return _impl->boundJoints;
}
void PhSkinComponent3d::setBoundJoints(const std::vector<std::string> &paths) {
  if (_impl->boundJoints == paths)
    return;
  _impl->boundJoints = paths;
  _impl->makeBound();
  notifyPropertyChanged("boundJoints");
}
const std::vector<float> &PhSkinComponent3d::boundAt() const {
  return _impl->boundAt;
}
void PhSkinComponent3d::setBoundAt(const std::vector<float> &matrices) {
  if (_impl->boundAt == matrices)
    return;
  _impl->boundAt = matrices;
  _impl->makeBound();
  notifyPropertyChanged("boundAt");
}

PhRef<PhSkin3dResource> PhSkinComponent3d::usedSkin() const {
  return _impl->bound ? PhRef<PhSkin3dResource>(_impl->bound) : skin();
}

std::shared_ptr<const PhMesh3d> PhSkinComponent3d::restMesh() const {
  const PhNode3d *owner = node();
  const auto *shape =
      owner ? owner->getComponent<PhMeshComponent3d>() : nullptr;
  const PhRef<PhMesh3dResource> resource =
      shape ? shape->mesh() : PhRef<PhMesh3dResource>();
  if (!resource)
    return nullptr;
  std::shared_ptr<const PhMesh3d> mesh = resource->mesh();
  if (!_impl->bound)
    return mesh && mesh->isSkinned() ? mesh : nullptr;
  return _impl->work && _impl->work->mesh == mesh ? _impl->weightedOf(mesh)
                                                  : nullptr;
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
  const std::shared_ptr<const PhMesh3d> rest = resource->mesh();
  std::shared_ptr<const PhMesh3d> source = rest;
  if (impl.bound && source) {
    impl.weigh(source);
    // A frame of a movie is not made without them.
    PhShowClock::waitUntil("the weights of " + owner->name(),
                           [&] { return impl.work->isDone(); });
  }
  if (auto *morphs = owner->getComponent<PhMorphTargetsComponent3d>();
      morphs && morphs->isEnabled()) {
    morphs->morph();
    if (PhMesh3dResource *moved = morphs->morphedMesh())
      source = moved->mesh();
  }
  if (impl.bound && source) {
    if (!impl.work->isDone()) {
      if (impl.valid || !impl.saysWeighing)
        impl.fail(PhDiagnostic::info("Working out what follows which bone."));
      impl.saysWeighing = true;
      return;
    }
    impl.saysWeighing = false;
    source = impl.weightedOf(source);
    if (!source)
      return impl.fail(PhDiagnostic::error(
          "The mesh has no surface that could follow the bones."));
  }
  if (!source->isSkinned())
    return impl.fail(PhDiagnostic::error(
        "The mesh has no influences: choose the skeleton and then Bind to "
        "Skeleton."));
  const PhSkin3dResource *skin =
      impl.bound ? impl.bound.get() : impl.skin.get();
  if (!skin)
    return impl.fail(PhDiagnostic::info(
        "Choose the skin, or the skeleton and then Bind to Skeleton."));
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
      onGpu = impl.bendOnGpu(scene->meshBends(), rest);
    } else {
      PhMeshBends3d own;
      onGpu = impl.bendOnGpu(own, rest);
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
      .typeMeta(PhMeta::ComponentCommands, "BindSkinCommand UnbindSkinCommand")
      .property("skin", &PhSkinComponent3d::skin, &PhSkinComponent3d::setSkin)
      .meta(PhMeta::Description,
            "The joints that bend the mesh and where each was when it was "
            "bound: a model's skin, made when it is imported.")
      .property("skeleton", &PhSkinComponent3d::skeleton,
                &PhSkinComponent3d::setSkeleton)
      .meta(PhMeta::Description,
            "The node the skin's joints are found under, by their paths: the "
            "model's root.")
      .method("bind", &PhSkinComponent3d::bind)
      .meta(PhMeta::Description,
            "Has the mesh follow the bones under Skeleton, from where both are "
            "now: how much each part of it follows each bone is worked out. "
            "Lay the bones into the mesh first.")
      .method("unbind", &PhSkinComponent3d::unbind)
      .meta(PhMeta::Description, "Back to the skin of the model, if any.")
      .readOnlyProperty("isBound", &PhSkinComponent3d::isBound)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("boundJoints", &PhSkinComponent3d::boundJoints,
                &PhSkinComponent3d::setBoundJoints)
      .meta(PhMeta::EditorVisible, false)
      .property("boundAt", &PhSkinComponent3d::boundAt,
                &PhSkinComponent3d::setBoundAt)
      .meta(PhMeta::EditorVisible, false)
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
