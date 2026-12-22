#include "scene/3d/components/PhParticleComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPointCloudResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhPointCloudRendererComponent3d.hpp"
#include "scene/3d/components/PhSensorComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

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

} // namespace

PhParticleComponent3d::PhParticleComponent3d() = default;
PhParticleComponent3d::~PhParticleComponent3d() = default;

bool PhParticleComponent3d::drawsInPass(PhRender3dPass pass) const {
  return pass == PhRender3dPass::Transparent;
}

void PhParticleComponent3d::lateUpdateContent() {
  using Kind = PhParticleSystem::Source::Kind;
  const PhMatrix4f world =
      node() ? node()->worldMatrix() : PhMatrix4f::Identity();
  const bool local = space() == PhParticleSpace::Local;
  PhParticleSystem::Source from;
  PhMatrix4f fromWorld = world;
  // Held until the particles are prepared.
  PhMesh3dResource::View mesh;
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
        mesh = drawn->view();
      if (rest && drawn && rest->vertexCount() != drawn->vertexCount())
        rest = drawn;
      if (rest && mesh && _surface.update(rest->mesh())) {
        from.vertices = mesh.vertexBuffer();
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
  prepareParticles(local ? PhMatrix4f::Identity() : world, from,
                   local ? world.inverse() * fromWorld : fromWorld);
}

void PhParticleComponent3d::prepareView3d(const PhRender3dContext &context) {
  sortParticles(context.commandBuffer, viewOf(context));
}

bool PhParticleComponent3d::readsSceneDepth() const {
  const auto shown = particles();
  return shown && shown->settings()->softness > 0.0f && liveCount() > 0;
}

void PhParticleComponent3d::render3d(const PhRender3dContext &context) {
  if (context.pass == PhRender3dPass::Transparent)
    drawParticles(context.commandBuffer, viewOf(context));
}

PhParticleSystem::View
PhParticleComponent3d::viewOf(const PhRender3dContext &context) const {
  PhParticleSystem::View view;
  if (node() && space() == PhParticleSpace::Local)
    view.model = node()->worldMatrix();
  view.viewProjection = context.viewProjection;
  view.cameraPosition = context.cameraPosition;
  view.viewportHeight = context.viewportHeight;
  view.sampleCount = context.sampleCount;
  view.sceneDepth = context.sceneDepth;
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
}
