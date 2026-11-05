#include "PhMeshComponent3d.hpp"
#include "PhAABB.hpp"
#include "PhDeformableComponent3d.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMorphTargetsComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhSkinComponent3d.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>

namespace {

// Möller–Trumbore over the mesh in its own local space. Returns the nearest
// positive hit distance along (origin, dir), or t = -1 if the ray misses, with
// the material slot the hit triangle is drawn with. `dir` is the local
// (un-normalized) ray direction, so the returned t matches the world ray's t
// and stays comparable across nodes.
PhMeshComponent3d::SurfaceHit raycastMeshLocal(const PhMesh3dResource &mesh,
                                               const PhVector3f &origin,
                                               const PhVector3f &dir) {
  PhMeshComponent3d::SurfaceHit best;
  const uint8_t *vbytes = mesh.getVertexData().data();
  const uint8_t *ibytes = mesh.getIndexData().data();
  if (!vbytes || !ibytes)
    return best;

  const size_t vstride = sizeof(PhMesh3dResource::Vertex);
  const uint32_t vcount = mesh.getVertexCount();
  const uint32_t icount = mesh.getIndexCount();
  const uint32_t *indices = reinterpret_cast<const uint32_t *>(ibytes);
  auto pos = [&](uint32_t idx) -> PhVector3f {
    return reinterpret_cast<const PhMesh3dResource::Vertex *>(vbytes +
                                                              idx * vstride)
        ->position;
  };

  constexpr float eps = 1e-7f;
  auto testTri = [&](uint32_t i0, uint32_t i1, uint32_t i2, uint32_t slot) {
    if (i0 >= vcount || i1 >= vcount || i2 >= vcount)
      return;
    const PhVector3f v0 = pos(i0);
    const PhVector3f e1 = pos(i1) - v0;
    const PhVector3f e2 = pos(i2) - v0;
    const PhVector3f p = dir.cross(e2);
    const float det = e1.dot(p);
    if (std::abs(det) < eps)
      return;
    const float inv = 1.0f / det;
    const PhVector3f tv = origin - v0;
    const float u = tv.dot(p) * inv;
    if (u < 0.0f || u > 1.0f)
      return;
    const PhVector3f q = tv.cross(e1);
    const float v = dir.dot(q) * inv;
    if (v < 0.0f || u + v > 1.0f)
      return;
    const float t = e2.dot(q) * inv;
    if (t > eps && (best.t < 0.0f || t < best.t)) {
      const auto vertex = [&](uint32_t idx) {
        return reinterpret_cast<const PhMesh3dResource::Vertex *>(
            vbytes + idx * vstride);
      };
      const PhVector2f uv((1.0f - u - v) * vertex(i0)->texCoord +
                          u * vertex(i1)->texCoord + v * vertex(i2)->texCoord);
      best = {t, slot, e1.cross(e2), uv};
    }
  };

  // Sub-mesh index ranges are relative to each sub-mesh's vertexOffset (the GPU
  // adds it at draw time), so mirror that here. No sub-meshes => flat range,
  // drawn with the first slot.
  const auto &subs = mesh.getSubMeshes();
  if (subs.empty()) {
    for (uint32_t i = 0; i + 2 < icount; i += 3)
      testTri(indices[i], indices[i + 1], indices[i + 2], 0);
  } else {
    for (const auto &s : subs) {
      const uint32_t off = static_cast<uint32_t>(s.vertexOffset);
      for (uint32_t k = 0; k + 2 < s.indexCount; k += 3) {
        const uint32_t base = s.firstIndex + k;
        if (base + 2 >= icount)
          break;
        testTri(off + indices[base], off + indices[base + 1],
                off + indices[base + 2], s.materialSlotIndex);
      }
    }
  }
  return best;
}

// Lines have no area for a ray to hit, so they are picked the way they are
// seen: within a few pixels of the cursor on screen. The returned t is the ray
// distance to the nearest such point, comparable with a surface hit.
float pickLines(const PhMesh3dResource &mesh, const PhMatrix4f &world,
                const PhPickContext &context) {
  constexpr float radiusPx = 5.0f;
  const uint8_t *vbytes = mesh.getVertexData().data();
  const uint8_t *ibytes = mesh.getIndexData().data();
  if (!vbytes || !ibytes || context.viewportWidth <= 0.0f ||
      context.viewportHeight <= 0.0f)
    return -1.0f;

  const uint32_t vcount = mesh.getVertexCount();
  const uint32_t icount = mesh.getIndexCount();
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
  const uint8_t *vbytes = mesh.getVertexData().data();
  const uint8_t *ibytes = mesh.getIndexData().data();
  if (!vbytes || !ibytes)
    return false;
  const uint32_t vcount = mesh.getVertexCount();
  const uint32_t icount = mesh.getIndexCount();
  const auto *vertices =
      reinterpret_cast<const PhMesh3dResource::Vertex *>(vbytes);
  const auto *indices = reinterpret_cast<const uint32_t *>(ibytes);

  if (mesh.getTopology() == PhMesh3d::Topology::Lines) {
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
  const auto &subs = mesh.getSubMeshes();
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

struct PhMeshComponent3d::Impl {
  PhResourceClaim<PhMesh3dResource> mesh;
  bool active = false;
};

PhMeshComponent3d::PhMeshComponent3d() : _impl(std::make_unique<Impl>()) {}

PhMeshComponent3d::~PhMeshComponent3d() = default;

void PhMeshComponent3d::setMesh(PhSharedRef<PhMesh3dResource> mesh) {
  if (_impl->mesh.get() == mesh.get())
    return;
  _impl->mesh.set(mesh.shared());
  if (_impl->active)
    _impl->mesh.setActive(true);
  notifyPropertyChanged("mesh");
}

PhSharedRef<PhMesh3dResource> PhMeshComponent3d::getMesh() const {
  return _impl->mesh.shared();
}

PhMesh3dResource *PhMeshComponent3d::getRenderMesh() const {
  if (auto *node = getNode()) {
    if (auto *body = node->getComponent<PhDeformableComponent3d>();
        body && body->isEnabled() && body->getDeformedMesh())
      return getDrawnMesh();
    if (auto *skin = node->getComponent<PhSkinComponent3d>();
        skin && skin->isEnabled())
      if (PhMesh3dResource *bent = skin->getGpuSkinnedMesh())
        return bent;
  }
  return getDrawnMesh();
}

PhMesh3dResource *PhMeshComponent3d::getDrawnMesh() const {
  if (auto *node = getNode()) {
    // A soft body's own shape, then a skin's bend, then the blend shapes.
    if (auto *body = node->getComponent<PhDeformableComponent3d>();
        body && body->isEnabled())
      if (PhMesh3dResource *deformed = body->getDeformedMesh())
        return deformed;
    if (auto *skin = node->getComponent<PhSkinComponent3d>();
        skin && skin->isEnabled())
      if (PhMesh3dResource *bent = skin->getSkinnedMesh())
        return bent;
    if (auto *morphs = node->getComponent<PhMorphTargetsComponent3d>();
        morphs && morphs->isEnabled())
      if (PhMesh3dResource *moved = morphs->getMorphedMesh())
        return moved;
  }
  return _impl->mesh.get();
}

float PhMeshComponent3d::pick(const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !getNode())
    return -1.0f;
  PhMesh3dResource *mesh = getDrawnMesh();
  if (!mesh)
    return -1.0f;
  if (mesh->getTopology() == PhMesh3d::Topology::Lines)
    return pickLines(*mesh, getNode()->getWorldMatrix(), context);
  return pickSurface(context).t;
}

PhMeshComponent3d::SurfaceHit
PhMeshComponent3d::pickSurface(const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !getNode())
    return {};
  PhMesh3dResource *mesh = getDrawnMesh();
  if (!mesh || mesh->getTopology() == PhMesh3d::Topology::Lines)
    return {};
  const PhAABB &bounds = mesh->getLocalBounds();
  if (!bounds.isValid())
    return {};

  // Transform the ray into the node's local space once (cheaper than per
  // triangle). Direction stays un-normalized so t is preserved across the
  // transform and stays comparable with other components' world-space t.
  const PhMatrix4f invWorld = getNode()->getWorldMatrix().inverse();
  auto toLocal = [&](const PhVector3f &v, float wc) -> PhVector3f {
    auto r = invWorld * PhVector4f(v.x(), v.y(), v.z(), wc);
    return PhVector3f(r(0), r(1), r(2));
  };
  const PhVector3f lo = toLocal(context.rayOrigin, 1.0f);
  const PhVector3f ld = toLocal(context.rayDirection, 0.0f);

  float tAabb;
  if (!bounds.intersectRay(lo, ld, tAabb))
    return {};
  SurfaceHit hit = raycastMeshLocal(*mesh, lo, ld);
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
  if (hasFlag(PhComponentFlag::EditorOnly) || !getNode())
    return false;
  PhMesh3dResource *mesh = getDrawnMesh();
  if (!mesh)
    return false;
  const PhRectPickContext local =
      context.withModel(getNode()->getWorldMatrix());
  if (!local.mayOverlap(mesh->getLocalBounds()))
    return false;
  return anyPrimitive(*mesh, [&](std::span<const PhVector3f> primitive) {
    return local.overlaps(primitive);
  });
}

void PhMeshComponent3d::onLoad() {
  _impl->active = true;
  _impl->mesh.setActive(true);
}

void PhMeshComponent3d::onUnload() {
  _impl->active = false;
  _impl->mesh.setActive(false);
}

PH_REGISTRATION {
  PhType<PhMeshComponent3d>("MeshComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Mesh")
      .type_meta(PhMeta::PresetCategory, "Geometry")
      .type_meta(PhMeta::CompanionComponents, "MeshRendererComponent3d")
      // Mesh is stored as a resource reference (id), resolved on load. Imported
      // model parts are published into the ResourceServer with stable ids, so
      // it edits as an ordinary object reference in the inspector.
      .property("mesh", &PhMeshComponent3d::getMesh,
                &PhMeshComponent3d::setMesh);
}
