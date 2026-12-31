#include "scene/3d/components/PhParticleForceComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhShapeOutline3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhSolidComponent3d.hpp"
#include "scene/3d/components/PhVolumeFieldComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <string>

namespace {

const PhColor kGizmoColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kMarkerRadiusPx = 16.0f;

PhVector3f originOf(const PhMatrix4f &world) {
  return {world(0, 3), world(1, 3), world(2, 3)};
}

} // namespace

PhParticleForceComponent3d::PhParticleForceComponent3d() = default;
PhParticleForceComponent3d::~PhParticleForceComponent3d() = default;

void PhParticleForceComponent3d::setRadius(float radius) {
  radius = std::max(radius, 0.0f);
  if (_radius == radius)
    return;
  _radius = radius;
  notifyPropertyChanged("radius");
}

void PhParticleForceComponent3d::setBoxSize(const PhVector3f &size) {
  const PhVector3f kept(std::max(size.x(), 0.0f), std::max(size.y(), 0.0f),
                        std::max(size.z(), 0.0f));
  if (_boxSize == kept)
    return;
  _boxSize = kept;
  notifyPropertyChanged("boxSize");
}

void PhParticleForceComponent3d::setLength(float length) {
  length = std::max(length, 0.0f);
  if (_length == length)
    return;
  _length = length;
  notifyPropertyChanged("length");
}

void PhParticleForceComponent3d::setReach(float reach) {
  change(&PhParticleForce::reach, std::max(reach, 0.0f), "reach");
}

void PhParticleForceComponent3d::setFollow(float follow) {
  change(&PhParticleForce::follow, follow, "follow");
}

void PhParticleForceComponent3d::setTarget(PhRef<PhNode3d> target) {
  if (_target.get() == target.get())
    return;
  _target = std::move(target);
  notifyPropertyChanged("target");
}

std::shared_ptr<const PhDistanceField>
PhParticleForceComponent3d::field(const PhNode3d &shown) const {
  const auto *component = shown.getComponent<PhMeshComponent3d>();
  // As it is bent now.
  auto *mesh = component ? component->drawnMesh() : nullptr;
  return _baker.of(mesh ? mesh->mesh() : nullptr);
}

PhParticleSystem::Force PhParticleForceComponent3d::placed() const {
  PhParticleSystem::Force placed;
  placed.id = std::hash<std::string>{}(id());
  placed.force = force();
  if (!force().hasArea()) {
    const PhNode3d *const of = shown();
    if (!of || !of->isActiveInHierarchy())
      return placed;
    placed.matrix = of->worldMatrix();
    if (force().kind == PhParticleForceKind::Surface) {
      const auto *solid = of->getComponent<PhSolidComponent3d>();
      if (solid && !of->getComponent<PhMeshComponent3d>()) {
        const auto measured = solid->measured();
        placed.field = measured.field;
        placed.matrix = measured.frame;
      } else {
        placed.field = field(*of);
      }
    } else if (const auto *volume =
                   of->getComponent<PhVolumeFieldComponent3d>();
               volume && volume->isEnabled()) {
      placed.flow = volume->air();
      placed.halfSize = PhVector3f(volume->settings().size * 0.5f);
    }
    return placed;
  }
  PhTransformf frame(node() ? node()->worldMatrix() : PhMatrix4f::Identity());
  const float reach =
      force().area == PhFalloffArea::Linear ? _length * 0.5f : _radius;
  const PhVector3f half = force().area == PhFalloffArea::Box
                              ? PhVector3f(_boxSize * 0.5f)
                              : PhVector3f(reach, reach, reach);
  placed.halfSize = half.cwiseProduct(PhVector3f(frame.scale().cwiseAbs()));
  frame.setScale({1.0f, 1.0f, 1.0f});
  placed.matrix = frame.toMatrix();
  return placed;
}

PhParticleSystem::Force PhParticleForceComponent3d::placedForBodies() const {
  PhParticleSystem::Force force = placed();
  if (force.force.kind == PhParticleForceKind::Field && force.flow.texture)
    force.air = shown()->getComponent<PhVolumeFieldComponent3d>()->airRead();
  return force;
}

void PhParticleForceComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  if (!node())
    return;
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;
  const PhVector3f origin = originOf(node()->worldMatrix());
  const float pixel = context.worldPerPixel(origin);

  // Four darts round a dot, pointing the way it works.
  context.batch.addPoint(origin, 5.0f, color);
  const bool inwards = (force().kind == PhParticleForceKind::Attract ||
                        force().kind == PhParticleForceKind::Surface) &&
                       (force().strength >= 0.0f) != force().outside;
  for (int i = 0; i < 4; ++i) {
    const float angle = (float(i) + 0.5f) * std::numbers::pi_v<float> / 2.0f;
    const PhVector3f out = context.cameraRight * std::cos(angle) +
                           context.cameraUp * std::sin(angle);
    context.batch.addLine(origin + out * (6.0f * pixel),
                          origin + out * (14.0f * pixel), 2.0f, color);
    context.batch.addPoint(origin + out * ((inwards ? 6.0f : 14.0f) * pixel),
                           4.0f, color);
  }
  if (!context.selected || !force().hasArea())
    return;

  const PhParticleSystem::Force shown = placed();
  const PhShapeOutline3d outline{context.batch, shown.matrix, color};
  const PhVector3f x = PhVector3f::UnitX(), y = PhVector3f::UnitY(),
                   z = PhVector3f::UnitZ();
  outline.area(force(), shown.halfSize);

  // An arrow along a wind, or round an axis: as large on the screen anywhere.
  const float size = 60.0f * pixel;
  const float sign = force().strength < 0.0f ? -1.0f : 1.0f;
  if (force().kind == PhParticleForceKind::Wind) {
    const PhVector3f tip = y * (sign * size);
    outline.line(PhVector3f::Zero(), tip);
    for (const PhVector3f &side : {x, z, PhVector3f(-x), PhVector3f(-z)})
      outline.line(tip, tip * 0.75f + side * (size * 0.12f));
  } else if (force().kind == PhParticleForceKind::Vortex) {
    outline.line(y * -size, y * size);
    outline.circle(PhVector3f::Zero(), x, z, size * 0.5f);
    // Round +Y is from +Z on to +X.
    for (const float side : {1.0f, -1.0f}) {
      const PhVector3f tip = x * (size * 0.5f * side);
      const PhVector3f back = z * (size * 0.12f * side * sign);
      outline.line(tip, tip * 1.2f + back);
      outline.line(tip, tip * 0.8f + back);
    }
  }
}

float PhParticleForceComponent3d::pick(const PhPickContext &context) const {
  return node() ? context.hitMarker(originOf(node()->worldMatrix()),
                                    kMarkerRadiusPx)
                : -1.0f;
}

bool PhParticleForceComponent3d::pickRect(
    const PhRectPickContext &context) const {
  return node() && context.containsPoint(originOf(node()->worldMatrix()));
}

PH_REGISTRATION {
  using C = PhParticleForceComponent3d;
  PhType<C> type("ParticleForceComponent3d");
  type.module("Scene3d").constructor<>().base<PhComponent3d>().typeMeta(
      PhMeta::PresetCategory, "Rendering");
  phRegisterParticleForce(type);
  type.readOnlyProperty("hasRadius",
                        [](const C &c) {
                          return c.force().area == PhFalloffArea::Sphere &&
                                 c.force().hasArea();
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("hasBox",
                        [](const C &c) {
                          return c.force().area == PhFalloffArea::Box &&
                                 c.force().hasArea();
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("hasTarget",
                        [](const C &c) { return !c.force().hasArea(); })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("radius", &C::radius, &C::setRadius)
      .meta(PhMeta::EditorVisibleWhen, "hasRadius")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The sphere's.")
      .property("boxSize", &C::boxSize, &C::setBoxSize)
      .meta(PhMeta::EditorVisibleWhen, "hasBox")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The box's, from side to side.")
      .property("length", &C::length, &C::setLength)
      .meta(PhMeta::EditorVisibleWhen, "isLinear")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far it is from where there is nothing of it to where there "
            "is all of it, the node in the middle.")
      .property("target", &C::target, &C::setTarget)
      .meta(PhMeta::EditorVisibleWhen, "hasTarget")
      .meta(PhMeta::Description,
            "Surface: the node whose mesh or Solid they are drawn to; one that "
            "is bent they follow a little behind. Field: the node whose Volume "
            "Field "
            "takes them along. This node's own for none.")
      .property("follow", &C::follow, &C::setFollow)
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, PhParticleForceKind::Field)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "How many times as fast as the air they go.")
      .property("reach", &C::reach, &C::setReach)
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, PhParticleForceKind::Surface)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far from the surface it works. 0 is any distance.");
}
