#include "scene/3d/components/PhMeshComponent3d.hpp"

#include "math/PhAABB.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "scene/3d/PhMeshBends3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"
#include "scene/3d/components/PhMeshRebuildComponents3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhMorphTargetsComponent3d.hpp"
#include "scene/3d/components/PhMovingMeshComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/3d/components/physics/PhDeformableComponent3d.hpp"
#include "scene/3d/components/physics/PhSimulatedShape3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>

namespace {

// Lines have no area for a ray to hit, so they are picked the way they are
// seen: within a few pixels of the cursor on screen. The returned t is the ray
// distance to the nearest such point, comparable with a surface hit.
float pickLines(const PhMesh3dResource &mesh, const PhMatrix4f &world,
                const PhPickContext &context) {
  constexpr float radiusPx = 5.0f;
  const uint8_t *vbytes = mesh.vertexData().data();
  const uint8_t *ibytes = mesh.indexData().data();
  if (!vbytes || !ibytes || context.viewportWidth <= 0.0f ||
      context.viewportHeight <= 0.0f)
    return -1.0f;

  const uint32_t vcount = mesh.vertexCount();
  const uint32_t icount = mesh.indexCount();
  const auto *vertices =
      reinterpret_cast<const PhMesh3dResource::Vertex *>(vbytes);
  const auto *indices = reinterpret_cast<const uint32_t *>(ibytes);
  const PhMatrix4f mvp = context.viewProjection * world;

  struct Projected {
    PhVector2f screen;
    PhVector3f world;
    bool visible = false;
  };
  auto project = [&](uint32_t index) {
    Projected p;
    const PhVector3f &local = vertices[index].position;
    const PhVector4f homogeneous(local.x(), local.y(), local.z(), 1.0f);
    const auto clip = mvp * homogeneous;
    const float w = clip(3);
    if (w <= 1e-6f)
      return p;
    p.screen = PhVector2f((clip(0) / w * 0.5f + 0.5f) * context.viewportWidth,
                          (0.5f - clip(1) / w * 0.5f) * context.viewportHeight);
    const auto position = world * homogeneous;
    p.world = PhVector3f(position(0), position(1), position(2));
    p.visible = true;
    return p;
  };

  float best = -1.0f;
  for (uint32_t i = 0; i + 1 < icount; i += 2) {
    if (indices[i] >= vcount || indices[i + 1] >= vcount)
      continue;
    const Projected a = project(indices[i]);
    const Projected b = project(indices[i + 1]);
    if (!a.visible || !b.visible)
      continue;
    const PhVector2f ab = b.screen - a.screen;
    const float lengthSq = ab.squaredNorm();
    const float s =
        lengthSq > 0.0f
            ? std::clamp((context.cursor - a.screen).dot(ab) / lengthSq, 0.0f,
                         1.0f)
            : 0.0f;
    if ((a.screen + ab * s - context.cursor).norm() > radiusPx)
      continue;
    // Screen-space parameter, not exact under perspective, but only the depth
    // ordering against other hits depends on it.
    const PhVector3f point = a.world + (b.world - a.world) * s;
    const float t = (point - context.rayOrigin).dot(context.rayDirection);
    if (t > 0.0f && (best < 0.0f || t < best))
      best = t;
  }
  return best;
}

// Every primitive's corners in local space: triangles honour the sub-mesh
// ranges as the raycast does, lines are flat pairs as pickLines reads them.
// Stops when `visit` returns true and says so.
template <typename Visit>
bool anyPrimitive(const PhMesh3dResource &mesh, Visit &&visit) {
  const uint8_t *vbytes = mesh.vertexData().data();
  const uint8_t *ibytes = mesh.indexData().data();
  if (!vbytes || !ibytes)
    return false;
  const uint32_t vcount = mesh.vertexCount();
  const uint32_t icount = mesh.indexCount();
  const auto *vertices =
      reinterpret_cast<const PhMesh3dResource::Vertex *>(vbytes);
  const auto *indices = reinterpret_cast<const uint32_t *>(ibytes);

  if (mesh.topology() == PhMesh3d::Topology::Lines) {
    for (uint32_t i = 0; i + 1 < icount; i += 2) {
      if (indices[i] >= vcount || indices[i + 1] >= vcount)
        continue;
      const PhVector3f segment[2] = {vertices[indices[i]].position,
                                     vertices[indices[i + 1]].position};
      if (visit(std::span<const PhVector3f>(segment)))
        return true;
    }
    return false;
  }

  auto triangle = [&](uint32_t i0, uint32_t i1, uint32_t i2) {
    if (i0 >= vcount || i1 >= vcount || i2 >= vcount)
      return false;
    const PhVector3f corners[3] = {vertices[i0].position, vertices[i1].position,
                                   vertices[i2].position};
    return visit(std::span<const PhVector3f>(corners));
  };
  const auto &subs = mesh.subMeshes();
  if (subs.empty()) {
    for (uint32_t i = 0; i + 2 < icount; i += 3)
      if (triangle(indices[i], indices[i + 1], indices[i + 2]))
        return true;
    return false;
  }
  for (const auto &sub : subs) {
    const uint32_t off = static_cast<uint32_t>(sub.vertexOffset);
    for (uint32_t k = 0; k + 2 < sub.indexCount; k += 3) {
      const uint32_t base = sub.firstIndex + k;
      if (base + 2 >= icount)
        break;
      if (triangle(off + indices[base], off + indices[base + 1],
                   off + indices[base + 2]))
        return true;
    }
  }
  return false;
}

} // namespace

namespace {

// Whether anything on `node`, or on the one above it, has a say in what its
// mesh is drawn as.
bool mayChange(const PhNode3d &node) {
  for (const PhNode3d *each :
       {&node, static_cast<const PhNode3d *>(node.parent())}) {
    const size_t count = each ? each->componentCount() : 0;
    for (size_t i = 0; i < count; ++i)
      if (each->getComponentAt(i)->changesMesh())
        return true;
  }
  return false;
}

// As physics bends it; null where nothing does.
PhMesh3dResource *simulatedMesh(const PhNode3d &node) {
  for (const PhComponent3d *each : node.eachComponent())
    if (each->isEnabled())
      if (const auto *shape = dynamic_cast<const PhSimulatedShape3d *>(each))
        if (PhMesh3dResource *mesh = shape->deformedMesh())
          return mesh;
  return nullptr;
}

} // namespace

struct PhMeshComponent3d::Impl {
  PhRef<PhMesh3dResource> mesh;
};

PhMeshComponent3d::PhMeshComponent3d() : _impl(std::make_unique<Impl>()) {}

PhMeshComponent3d::~PhMeshComponent3d() = default;

void PhMeshComponent3d::setMesh(PhRef<PhMesh3dResource> mesh) {
  if (_impl->mesh.get() == mesh.get())
    return;
  _impl->mesh = mesh.shared();
  notifyPropertyChanged("mesh");
}

PhRef<PhMesh3dResource> PhMeshComponent3d::mesh() const {
  return _impl->mesh.shared();
}

PhMesh3dResource *PhMeshComponent3d::renderMesh() const {
  if (auto *owner = node(); owner && mayChange(*owner)) {
    if (PhMeshPartsComponent3d::takes(*owner))
      return nullptr;
    PhMesh3dResource *const made = PhMeshModifierComponent3d::resultOn(*owner);
    const auto *body = owner->getEnabledComponent<PhDeformableComponent3d>();
    if (body && !made)
      body->sendMesh();
    // Whoever asks has the GPU read it.
    if (const auto *scene = dynamic_cast<const PhScene3d *>(owner->scene()))
      scene->meshBends().send();
    if (made)
      return made;
    if (simulatedMesh(*owner))
      return unmodifiedMesh();
    if (auto *skin = owner->getComponent<PhSkinComponent3d>();
        skin && skin->isEnabled())
      if (PhMesh3dResource *bent = skin->gpuSkinnedMesh())
        return bent;
    return unmodifiedMesh();
  }
  return _impl->mesh.get();
}

bool PhMeshComponent3d::isDrawnAsItIs() const {
  return !node() || !mayChange(*node());
}

PhMesh3dResource *PhMeshComponent3d::drawnMesh() const {
  if (auto *owner = node(); owner && mayChange(*owner)) {
    if (PhMeshPartsComponent3d::takes(*owner))
      return nullptr;
    if (PhMesh3dResource *made = PhMeshModifierComponent3d::resultOn(*owner))
      return made;
    return unmodifiedMesh();
  }
  return _impl->mesh.get();
}

PhMesh3dResource *PhMeshComponent3d::unmodifiedMesh() const {
  if (auto *owner = node()) {
    // A soft body's own shape, then what the file has it move as, then a skin's
    // bend, then the blend shapes.
    if (PhMesh3dResource *deformed = simulatedMesh(*owner))
      return deformed;
    if (const auto *moving = owner->getComponent<PhMovingMeshComponent3d>();
        moving && moving->isEnabled())
      if (PhMesh3dResource *moved = moving->movedMesh())
        return moved;
    if (auto *skin = owner->getComponent<PhSkinComponent3d>();
        skin && skin->isEnabled())
      if (PhMesh3dResource *bent = skin->skinnedMesh())
        return bent;
    if (auto *morphs = owner->getComponent<PhMorphTargetsComponent3d>();
        morphs && morphs->isEnabled())
      if (PhMesh3dResource *moved = morphs->morphedMesh())
        return moved;
  }
  return _impl->mesh.get();
}

PhTouch3d PhMeshComponent3d::touch(const PhPictureRay3d &ray) const {
  // What only Mesh Copies beside it draws is where the copies are.
  if (const auto *on = node();
      on && !on->getComponent<PhMeshRendererComponent3d>())
    if (const auto *copies = on->getEnabledComponent<PhMeshCopiesComponent3d>();
        copies && !copies->mesh().get())
      return {};
  PhPickContext context;
  context.rayOrigin = ray.origin;
  context.rayDirection = ray.direction;
  const SurfaceHit hit = pickSurface(context);
  return {hit.t, hit.normal, hit.uv};
}

float PhMeshComponent3d::pick(const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return -1.0f;
  PhMesh3dResource *mesh = drawnMesh();
  if (!mesh)
    return -1.0f;
  if (mesh->topology() == PhMesh3d::Topology::Lines)
    return pickLines(*mesh, node()->worldMatrix(), context);
  return pickSurface(context).t;
}

PhMeshComponent3d::SurfaceHit
PhMeshComponent3d::raycast(const PhMesh3dResource &mesh,
                           const PhVector3f &origin,
                           const PhVector3f &direction, float farthest) {
  const PhMeshRayHit hit = mesh.raycast(origin, direction, farthest);
  return {hit.t, hit.materialSlot, hit.normal, hit.uv};
}

PhMeshComponent3d::SurfaceHit
PhMeshComponent3d::pickSurface(const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return {};
  PhMesh3dResource *mesh = drawnMesh();
  if (!mesh || mesh->topology() == PhMesh3d::Topology::Lines)
    return {};
  const PhAABB &bounds = mesh->localBounds();
  if (!bounds.isValid())
    return {};

  // Transform the ray into the node's local space once (cheaper than per
  // triangle). Direction stays un-normalized so t is preserved across the
  // transform and stays comparable with other components' world-space t.
  const PhMatrix4f invWorld = node()->worldMatrix().inverse();
  auto toLocal = [&](const PhVector3f &v, float wc) -> PhVector3f {
    auto r = invWorld * PhVector4f(v.x(), v.y(), v.z(), wc);
    return PhVector3f(r(0), r(1), r(2));
  };
  const PhVector3f lo = toLocal(context.rayOrigin, 1.0f);
  const PhVector3f ld = toLocal(context.rayDirection, 0.0f);

  float tAabb;
  if (!bounds.intersectRay(lo, ld, tAabb) || tAabb > context.farthest)
    return {};
  SurfaceHit hit = raycast(*mesh, lo, ld, context.farthest);
  if (hit.t >= 0.0f) {
    // A normal goes to world by the inverse transpose (a scale squeezes a
    // surface and tips its normal the other way).
    const Eigen::Vector3f n =
        invWorld.toEigen().topLeftCorner<3, 3>().transpose() *
        hit.normal.toEigen();
    hit.normal = n.squaredNorm() > 0.0f ? PhVector3f(n.normalized())
                                        : PhVector3f::UnitY();
  }
  return hit;
}

bool PhMeshComponent3d::pickRect(const PhRectPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return false;
  PhMesh3dResource *mesh = drawnMesh();
  if (!mesh)
    return false;
  const PhRectPickContext local = context.withModel(node()->worldMatrix());
  if (!local.mayOverlap(mesh->localBounds()))
    return false;
  return anyPrimitive(*mesh, [&](std::span<const PhVector3f> primitive) {
    return local.overlaps(primitive);
  });
}

PH_REGISTRATION {
  PhType<PhMeshComponent3d>("MeshComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Mesh")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::CompanionComponents, "MeshRendererComponent3d")
      .typeMeta(PhMeta::TellsChanges)
      // Mesh is stored as a resource reference (id), resolved on load. Imported
      // model parts are published into the ResourceServer with stable ids, so
      // it edits as an ordinary object reference in the inspector.
      .property("mesh", &PhMeshComponent3d::mesh, &PhMeshComponent3d::setMesh);
}
