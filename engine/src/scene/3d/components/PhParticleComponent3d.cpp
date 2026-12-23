#include "scene/3d/components/PhParticleComponent3d.hpp"

#include "core/PhHash.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhMeshPlacements.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/3d/PhCollisionShapeResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhPointCloudResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhPointCloudRendererComponent3d.hpp"
#include "scene/3d/components/PhSensorComponent3d.hpp"
#include "scene/3d/components/physics/PhColliderComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>
#include <span>
#include <string>
#include <utility>

namespace {

// White, and the orange every selected gizmo turns.
const PhColor kGizmoColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kGizmoWidthPx = 2.0f;
// The marker: a spray of dots, all of it clickable.
constexpr float kMarkerRadiusPx = 20.0f;
constexpr float kPi = std::numbers::pi_v<float>;

PhVector3f originOf(const PhMatrix4f &world) {
  return {world(0, 3), world(1, 3), world(2, 3)};
}

// A shape's outline, in the emitter's own space.
struct Outline {
  PhPrimitiveBatch &batch;
  const PhMatrix4f &world;
  const PhColor &color;

  PhVector3f place(const PhVector3f &point) const {
    const auto p = world * PhVector4f(point.x(), point.y(), point.z(), 1.0f);
    return {p(0), p(1), p(2)};
  }
  void line(const PhVector3f &from, const PhVector3f &to) const {
    batch.addLine(place(from), place(to), kGizmoWidthPx, color);
  }
  // Points rather than addCircle's axes: a node may stretch it.
  void circle(const PhVector3f &center, const PhVector3f &right,
              const PhVector3f &up, float radius) const {
    if (radius <= 0.0f)
      return;
    std::array<PhVector3f, 48> points;
    for (size_t i = 0; i < points.size(); ++i) {
      const float angle = 2.0f * kPi * float(i) / float(points.size());
      points[i] = place(
          center + (right * std::cos(angle) + up * std::sin(angle)) * radius);
    }
    batch.addPolyline(points.data(), points.size(), kGizmoWidthPx, color, true);
  }
  void box(const PhVector3f &size) const {
    for (int axis = 0; axis < 3; ++axis)
      for (int side = 0; side < 4; ++side) {
        PhVector3f from = size * 0.5f;
        from[(axis + 1) % 3] *= side & 1 ? 1.0f : -1.0f;
        from[(axis + 2) % 3] *= side & 2 ? 1.0f : -1.0f;
        PhVector3f to = from;
        to[axis] = -from[axis];
        line(from, to);
      }
  }
  // Where those that set off from a circle of `radius`, leaning out as far as
  // `lean`, are after `length`.
  void launch(float radius, float lean, float length) const {
    const PhVector3f x = PhVector3f::UnitX(), y = PhVector3f::UnitY(),
                     z = PhVector3f::UnitZ();
    const float height = std::cos(lean) * length;
    const float reach = radius + std::sin(lean) * length;
    circle(PhVector3f::Zero(), x, z, radius);
    circle(y * height, x, z, reach);
    for (const PhVector3f &out : {x, z, PhVector3f(-x), PhVector3f(-z)})
      line(out * radius, out * reach + y * height);
  }
};

// The shapes under `node` that particles can meet, in the world, with how far
// from `origin` each begins.
void collectColliders(
    const PhNode3d &node, uint32_t mask, const PhVector3f &origin,
    std::vector<std::pair<float, PhParticleSystem::Collider>> &found) {
  using Shape = PhParticleSystem::Collider::Shape;
  if (!node.isActiveInHierarchy())
    return;
  for (const auto *component : node.getComponents<PhColliderComponent3d>()) {
    const auto resource = component->shape();
    const auto *given = resource.get();
    if (!given || !component->isEnabled() || component->isTrigger() ||
        component->hasFlag(PhComponentFlag::EditorOnly) ||
        !(component->layer() & mask))
      continue;
    PhParticleSystem::Collider collider;
    const float radius = given->radius();
    switch (given->shapeType()) {
    case PhCollisionShapeType::Plane:
      collider.shape = Shape::Plane;
      break;
    case PhCollisionShapeType::Box:
      collider.shape = Shape::Box;
      collider.size = given->halfExtents();
      break;
    case PhCollisionShapeType::Sphere:
      collider.shape = Shape::Capsule;
      collider.size = {radius, 0.0f, 0.0f};
      break;
    case PhCollisionShapeType::Capsule:
      collider.shape = Shape::Capsule;
      collider.size = {radius, given->height() * 0.5f - radius, 0.0f};
      break;
    case PhCollisionShapeType::Cylinder:
      collider.shape = Shape::Cylinder;
      collider.size = {radius, given->height() * 0.5f, 0.0f};
      break;
    case PhCollisionShapeType::Ellipsoid:
      collider.shape = Shape::Ellipsoid;
      collider.size = given->halfExtents();
      break;
    case PhCollisionShapeType::ConvexHull:
    case PhCollisionShapeType::TriangleMesh:
    case PhCollisionShapeType::HeightField:
      continue;
    }
    collider.id = std::hash<std::string>{}(component->id());
    // A node's scale does not reach its shape, as in the physics.
    PhTransformf placed(node.worldMatrix() *
                        component->localTransform().toMatrix());
    placed.setScale({1.0f, 1.0f, 1.0f});
    collider.matrix = placed.toMatrix();
    const float away =
        collider.shape == Shape::Plane
            ? 0.0f
            : (placed.position() - origin).norm() - collider.size.norm();
    found.emplace_back(std::max(away, 0.0f), collider);
  }
  for (size_t i = 0; i < node.childCount(); ++i)
    collectColliders(*node.getChild(i), mask, origin, found);
}

} // namespace

PhParticleComponent3d::PhParticleComponent3d()
    : _plain(std::make_shared<PhPbrMaterial3dResource>()) {}
PhParticleComponent3d::~PhParticleComponent3d() = default;

void PhParticleComponent3d::setCastShadows(bool cast) {
  if (_castShadows == cast)
    return;
  _castShadows = cast;
  notifyPropertyChanged("castShadows");
}

void PhParticleComponent3d::setCollisionMask(uint32_t mask) {
  if (_collisionMask == mask)
    return;
  _collisionMask = mask;
  notifyPropertyChanged("collisionMask");
}

std::shared_ptr<PhMesh3dResource> PhParticleComponent3d::mesh() const {
  const auto shown = particles();
  return shown ? shown->mesh().shared() : nullptr;
}

bool PhParticleComponent3d::hasTrails() const {
  const auto shown = particles();
  return shown && shown->settings()->trail > 0.0f;
}

std::shared_ptr<PhSurfaceMaterial3dResource>
PhParticleComponent3d::material() const {
  const auto shown = particles();
  auto given = shown ? shown->material().shared() : nullptr;
  return given ? given : _plain;
}

PhMatrix4f PhParticleComponent3d::modelMatrix() const {
  return node() && space() == PhParticleSpace::Local ? node()->worldMatrix()
                                                     : PhMatrix4f::Identity();
}

float PhParticleComponent3d::unitSize() const {
  float size = std::cbrt(
      std::abs(modelMatrix().toEigen().topLeftCorner<3, 3>().determinant()));
  if (const auto shown = mesh())
    if (const PhAABB &bounds = shown->localBounds(); bounds.isValid())
      size *= (bounds.max - bounds.min).maxCoeff();
  return size;
}

std::vector<PhParticleSystem::Collider>
PhParticleComponent3d::colliders() const {
  std::vector<PhParticleSystem::Collider> found;
  const PhNode3d *root = node();
  if (!root)
    return found;
  while (root->parent())
    root = root->parent();
  const PhVector3f origin = originOf(node()->worldMatrix());
  const Eigen::Matrix4f toSpace = modelMatrix().toEigen().inverse();
  std::vector<std::pair<float, PhParticleSystem::Collider>> nearby;
  collectColliders(*root, _collisionMask, origin, nearby);
  const auto count = std::min(nearby.size(), PhParticleSystem::MaxColliders);
  std::ranges::stable_sort(nearby, {},
                           [](const auto &entry) { return entry.first; });
  for (auto &[distance, collider] : std::span(nearby).first(count)) {
    collider.matrix.toEigen() = toSpace * collider.matrix.toEigen();
    found.push_back(collider);
  }
  return found;
}

bool PhParticleComponent3d::hasLiveContent() const {
  return PhParticleHost::hasLiveContent() ||
         (mesh() && material()->hasLiveTexture());
}

void PhParticleComponent3d::onUpdateContent() {
  PhParticleHost::onUpdateContent();
  if (mesh())
    material()->updateTextures();
}

bool PhParticleComponent3d::drawsInPass(PhRender3dPass pass) const {
  if (pass == PhRender3dPass::Transparent)
    return !mesh() || material()->isTransparent() || hasTrails();
  return pass == PhRender3dPass::Opaque && mesh() &&
         !material()->isTransparent();
}

void PhParticleComponent3d::lateUpdateContent() {
  using Kind = PhParticleSystem::Source::Kind;
  const PhMatrix4f world =
      node() ? node()->worldMatrix() : PhMatrix4f::Identity();
  const bool local = space() == PhParticleSpace::Local;
  PhParticleSystem::Source from;
  PhMatrix4f fromWorld = world;
  // Held until the particles are prepared.
  PhMesh3dResource::View surface;
  PhPointCloudResource::Draw points;
  if (auto *owner = source().get()) {
    fromWorld = owner->worldMatrix();
    from.kind = Kind::Mesh;
    if (auto *shape = owner->getComponent<PhMeshComponent3d>()) {
      // The surface as it rests, where a skin or blend shapes move the same
      // vertices; a soft body's is its own.
      auto *drawn = shape->renderMesh();
      auto *rest = shape->mesh().get();
      if (drawn)
        surface = drawn->view();
      if (rest && drawn && rest->vertexCount() != drawn->vertexCount())
        rest = drawn;
      if (rest && surface && _surface.update(rest->mesh())) {
        from.vertices = surface.vertexBuffer();
        from.triangles = _surface.buffer();
        from.count = _surface.triangleCount();
      }
    } else {
      from.kind = Kind::Points;
      if (auto *cloud =
              owner->getComponent<PhPointCloudRendererComponent3d>()) {
        if (auto *resource = cloud->pointCloud().get())
          points = resource->takeDraw();
      } else if (auto *sensor = owner->getComponent<PhSensorComponent3d>()) {
        const auto shown = sensor->shownPoints();
        if (shown.cloud)
          points = shown.cloud->takeDraw();
        fromWorld = fromWorld * shown.toNode;
      }
      from.points = points.buffer.get();
      from.count = points.count;
    }
  } else if (sourceTexture()) {
    from = textureSource();
    const float aspect = from.texture
                             ? float(from.texture->width()) /
                                   float(std::max(from.texture->height(), 1u))
                             : 1.0f;
    const Eigen::Affine3f upright =
        Eigen::Translation3f(-0.5f * aspect, -0.5f, 0.0f) *
        Eigen::Scaling(aspect, 1.0f, 1.0f);
    fromWorld = world * PhMatrix4f(upright.matrix());
  }
  const auto shown = particles();
  if (shown && shown->settings()->collision != PhParticleCollision::None)
    setColliders(colliders(), unitSize());
  else
    setColliders({}, 1.0f);
  prepareParticles(local ? PhMatrix4f::Identity() : world, from,
                   local ? world.inverse() * fromWorld : fromWorld);
  if (mesh())
    placeParticles(modelMatrix());
}

void PhParticleComponent3d::prepareView3d(const PhRender3dContext &context) {
  const auto shown = particles();
  // Light added comes to the same in any order.
  if (shown && (mesh() ? material()->isTransparent()
                       : shown->settings()->blend == PhParticleBlend::Alpha))
    sortParticles(context.commandBuffer, viewOf(context));
}

bool PhParticleComponent3d::readsSceneDepth() const {
  const auto shown = particles();
  return shown && shown->settings()->softness > 0.0f && liveCount() > 0 &&
         (!mesh() || hasTrails());
}

void PhParticleComponent3d::render3d(const PhRender3dContext &context) {
  const bool copies = mesh() != nullptr;
  if (context.pass == PhRender3dPass::Transparent && (!copies || hasTrails())) {
    PhParticleSystem::View view = viewOf(context);
    view.trailsOnly = copies;
    drawParticles(context.commandBuffer, view);
  }
  if (copies)
    drawMeshes(context);
}

void PhParticleComponent3d::drawMeshes(const PhRender3dContext &context) {
  PhMeshPlacements placements = system().placements();
  const auto look = material();
  if (!placements ||
      look->isTransparent() != (context.pass == PhRender3dPass::Transparent))
    return;
  // Held for the whole draw (see PhMesh3dResource::View).
  const auto resource = mesh();
  const PhMesh3dResource::View view = resource->view();
  auto *vertices = view.vertexBuffer();
  auto *indices = view.indexBuffer();
  if (!vertices || !indices)
    return;
  if (!look->isTransparent())
    placements.order = nullptr;

  PhMaterialRenderContext drawn;
  drawn.mvp = context.viewProjection;
  drawn.modelMatrix = PhMatrix4f::Identity();
  drawn.viewProjection = context.viewProjection;
  drawn.cameraPosition = context.cameraPosition;
  drawn.time = context.time;
  drawn.fog = context.fog;
  drawn.lighting = context.lighting;
  drawn.shadingMode = context.shadingMode;
  drawn.topology = view.mesh().topology();
  drawn.sampleCount = context.sampleCount;
  drawn.mirrored = modelMatrix().determinant() < 0.0f;

  PhGpuCommandBuffer &commands = context.commandBuffer;
  commands.bindVertexBuffer(0, *vertices, 0);
  commands.bindIndexBuffer(*indices, 0, false);
  if (!look->bindPlaced(commands, drawn, placements))
    return;
  const auto &subMeshes = view.mesh().subMeshes();
  if (subMeshes.empty())
    commands.drawIndexed(view.mesh().indexCount(), placements.count, 0, 0, 0);
  for (const auto &sub : subMeshes)
    commands.drawIndexed(sub.indexCount, placements.count, sub.firstIndex,
                         sub.vertexOffset, 0);
}

uint64_t PhParticleComponent3d::depthSignature() const {
  const auto resource = mesh();
  if (!_castShadows || !resource || !system().placements())
    return 0;
  uint64_t signature = 0;
  PhHash::combine(signature, reinterpret_cast<uintptr_t>(resource.get()));
  PhHash::combine(signature, resource->version());
  PhHash::combine(signature, reinterpret_cast<uintptr_t>(this));
  PhHash::combine(signature, system().placementsVersion());
  phCombineCutout(signature, *material());
  return signature;
}

void PhParticleComponent3d::renderDepth3d(
    const PhDepthRender3dContext &context) {
  if (const auto resource = mesh(); _castShadows && resource)
    phDrawMeshDepth(context.commandBuffer, resource->view(),
                    context.viewProjection, system().placements(),
                    material().get());
}

PhParticleSystem::View
PhParticleComponent3d::viewOf(const PhRender3dContext &context) const {
  PhParticleSystem::View view;
  view.model = modelMatrix();
  view.viewProjection = context.viewProjection;
  view.cameraPosition = context.cameraPosition;
  view.viewportHeight = context.viewportHeight;
  view.sampleCount = context.sampleCount;
  view.sceneDepth = context.sceneDepth;
  view.fog = context.fog;
  return view;
}

void PhParticleComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!node())
    return;
  const PhMatrix4f world = node()->worldMatrix();
  const PhVector3f origin = originOf(world);
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;

  const float pixel = context.worldPerPixel(origin);
  context.batch.addPoint(origin, 5.0f, color);
  for (int row = 1; row <= 2; ++row)
    for (int i = -1; i <= 1; ++i) {
      const float angle = float(i) * 0.7f;
      const PhVector3f out = context.cameraRight * std::sin(angle) +
                             context.cameraUp * std::cos(angle);
      context.batch.addPoint(origin + out * (float(row) * 8.0f * pixel),
                             5.0f - float(row), color);
    }

  const auto shown = particles();
  if (!context.selected || !shown)
    return;
  if (source() || sourceTexture())
    return;
  // Where they are born, and which way they set off: as far as the fastest
  // comes in half a second.
  const auto settings = shown->settings();
  const Outline outline{context.batch, world, color};
  const PhVector3f &size = settings->shapeSize;
  const float lean = settings->spread * kPi / 180.0f;
  const float length =
      settings->speed.cwiseAbs().maxCoeff() * std::abs(speedScale()) * 0.5f;
  switch (settings->shape) {
  case PhParticleShape::Point:
    outline.launch(0.0f, lean, length);
    break;
  case PhParticleShape::Cone:
  case PhParticleShape::Circle:
    outline.launch(size.x(), lean, length);
    break;
  case PhParticleShape::Sphere: {
    const PhVector3f axes[] = {PhVector3f::UnitX(), PhVector3f::UnitY(),
                               PhVector3f::UnitZ()};
    for (int i = 0; i < 3; ++i) {
      const PhVector3f &right = axes[i], &up = axes[(i + 1) % 3];
      outline.circle(PhVector3f::Zero(), right, up, size.x());
      // Outwards, however they lean from there.
      outline.line(right * size.x(), right * (size.x() + length));
      outline.line(right * -size.x(), right * -(size.x() + length));
    }
    break;
  }
  case PhParticleShape::Box:
    outline.box(size);
    outline.launch(0.0f, lean, length);
    break;
  case PhParticleShape::Line:
    outline.line(PhVector3f::UnitX() * (size.x() * -0.5f),
                 PhVector3f::UnitX() * (size.x() * 0.5f));
    outline.launch(0.0f, lean, length);
    break;
  }
}

float PhParticleComponent3d::pick(const PhPickContext &context) const {
  return node() ? context.hitMarker(originOf(node()->worldMatrix()),
                                    kMarkerRadiusPx)
                : -1.0f;
}

bool PhParticleComponent3d::pickRect(const PhRectPickContext &context) const {
  return node() && context.containsPoint(originOf(node()->worldMatrix()));
}

PH_REGISTRATION {
  PhType<PhParticleComponent3d> type("ParticleComponent3d");
  type.module("Scene3d").constructor<>().base<PhComponent3d>().typeMeta(
      PhMeta::PresetCategory, "Rendering");
  phRegisterParticleHost(
      type, "A node to send them out from in place of the asset's shape: the "
            "surface of its mesh, its point cloud, or what its sensor "
            "measures.");
  type.property("castShadows", &PhParticleComponent3d::castShadows,
                &PhParticleComponent3d::setCastShadows)
      .meta(PhMeta::Description,
            "Copies of the asset's mesh cast shadows. A picture facing the "
            "camera never does.")
      .property("collisionMask", &PhParticleComponent3d::collisionMask,
                &PhParticleComponent3d::setCollisionMask)
      .meta(PhMeta::Description,
            "The layers of the colliders they run into, a bit each, where the "
            "asset says they collide.");
}
