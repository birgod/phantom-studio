#include "scene/2d/components/PhParticleForceComponent2d.hpp"

#include "math/PhMatrix.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/components/PhPhysicsComponent2d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

PhParticleForceComponent2d::PhParticleForceComponent2d() = default;
PhParticleForceComponent2d::~PhParticleForceComponent2d() = default;

void PhParticleForceComponent2d::setRadius(float radius) {
  radius = std::max(radius, 0.0f);
  if (_radius == radius)
    return;
  _radius = radius;
  notifyPropertyChanged("radius");
}

void PhParticleForceComponent2d::setBoxSize(const PhVector2f &size) {
  const PhVector2f kept(std::max(size.x(), 0.0f), std::max(size.y(), 0.0f));
  if (_boxSize == kept)
    return;
  _boxSize = kept;
  notifyPropertyChanged("boxSize");
}

void PhParticleForceComponent2d::setLength(float length) {
  length = std::max(length, 0.0f);
  if (_length == length)
    return;
  _length = length;
  notifyPropertyChanged("length");
}

PhParticleSystem::Force PhParticleForceComponent2d::placed() const {
  PhParticleSystem::Force placed;
  placed.id = std::hash<std::string>{}(id());
  placed.force = force();
  placed.flat = true;
  if (force().kind == PhParticleForceKind::Vortex)
    placed.axis = {0.0f, 0.0f, 1.0f};
  const PhNode2d *const owner = node();
  if (!owner)
    return placed;
  const PhMatrix4f world = owner->worldMatrix();
  const PhVector2f scale(std::hypot(world(0, 0), world(1, 0)),
                         std::hypot(world(0, 1), world(1, 1)));
  const float reach =
      force().area == PhFalloffArea::Linear ? _length * 0.5f : _radius;
  const PhVector2f half = force().area == PhFalloffArea::Box
                              ? PhVector2f(_boxSize * 0.5f)
                              : PhVector2f(reach, reach);
  placed.halfSize = {half.x() * scale.x(), half.y() * scale.y(), 1.0f};
  const PhVector2f at = PhPhysicsComponent2d::worldPositionOf(*owner);
  PhTransformf frame;
  frame.setPosition({at.x(), at.y(), 0.0f});
  frame.setRotation(PhQuaternionf(PhVector3f::UnitZ(),
                                  PhPhysicsComponent2d::worldAngleOf(*owner)));
  placed.matrix = frame.toMatrix();
  return placed;
}

void PhParticleForceComponent2d::drawGizmo(const PhGizmo2dContext &context) {
  if (!node())
    return;
  const PhParticleSystem::Force shown = placed();
  const PhColor color(1.0f, context.selected ? 0.6f : 1.0f,
                      context.selected ? 0.1f : 1.0f, 1.0f);
  const PhTransformf frame(shown.matrix);
  const auto at = [&](float x, float y) {
    return PhVector3f(frame.position() +
                      frame.rotation() * PhVector3f(x, y, 0.0f));
  };
  const auto line = [&](const PhVector3f &from, const PhVector3f &to) {
    context.batch.addLine(from, to, 2.0f, color);
  };
  const float size = 30.0f * context.worldPerPixel;
  const float sign = force().strength < 0.0f ? -1.0f : 1.0f;
  const PhVector3f x = frame.rotation() * PhVector3f::UnitX();
  const PhVector3f y = frame.rotation() * PhVector3f::UnitY();
  context.batch.addPoint(frame.position(), 5.0f, color);
  const auto arrow = [&](float fromX, float fromY, float toX, float toY) {
    const PhVector2f way(toX - fromX, toY - fromY);
    line(at(fromX, fromY), at(toX, toY));
    for (const float side : {0.2f, -0.2f})
      line(at(toX, toY), at(toX - 0.3f * way.x() - side * way.y(),
                            toY - 0.3f * way.y() + side * way.x()));
  };
  switch (force().kind) {
  case PhParticleForceKind::Wind:
    arrow(0.0f, 0.0f, 0.0f, sign * size);
    break;
  case PhParticleForceKind::Vortex:
    context.batch.addCircle(frame.position(), x, y, size * 0.6f, 2.0f, color);
    arrow(size * 0.6f, -0.2f * sign * size, size * 0.6f, 0.2f * sign * size);
    arrow(-size * 0.6f, 0.2f * sign * size, -size * 0.6f, -0.2f * sign * size);
    break;
  case PhParticleForceKind::Attract:
    for (const PhVector2f &out :
         {PhVector2f(1.0f, 0.0f), PhVector2f(0.0f, 1.0f),
          PhVector2f(-1.0f, 0.0f), PhVector2f(0.0f, -1.0f)}) {
      const float from = sign > 0.0f ? size : 0.4f * size;
      const float to = sign > 0.0f ? 0.4f * size : size;
      arrow(out.x() * from, out.y() * from, out.x() * to, out.y() * to);
    }
    break;
  default:
    context.batch.addCircle(frame.position(), x, y, size * 0.3f, 2.0f, color);
    break;
  }
  if (!context.selected || !force().hasArea())
    return;

  const PhVector3f &half = shown.halfSize;
  if (force().area == PhFalloffArea::Sphere) {
    context.batch.addCircle(frame.position(), PhVector3f(x * half.x()),
                            PhVector3f(y * half.y()), 1.0f, 1.5f, color);
  } else if (force().area == PhFalloffArea::Box) {
    const PhVector3f corners[] = {
        at(half.x(), half.y()), at(-half.x(), half.y()),
        at(-half.x(), -half.y()), at(half.x(), -half.y())};
    context.batch.addPolyline(corners, 4, 1.5f, color, true);
  } else if (force().area == PhFalloffArea::Linear &&
             force().direction != PhFalloffAxis::Z) {
    // A wedge, its point where there is nothing of it yet.
    const bool isAcross = force().direction == PhFalloffAxis::X;
    const float end =
        (isAcross ? half.x() : half.y()) * (force().outside ? -1.0f : 1.0f);
    const PhVector3f corners[] = {
        isAcross ? at(-end, 0.0f) : at(0.0f, -end),
        isAcross ? at(end, end * 0.25f) : at(end * 0.25f, end),
        isAcross ? at(end, end * -0.25f) : at(end * -0.25f, end)};
    context.batch.addPolyline(corners, 3, 1.5f, color, true);
  }
}

PH_REGISTRATION {
  using C = PhParticleForceComponent2d;
  PhType<C> type("ParticleForceComponent2d");
  type.module("Scene2d").constructor<>().base<PhComponent2d>();
  phRegisterParticleForce(type);
  const auto hasArea = [](const C &c, PhFalloffArea area) {
    return c.force().area == area && c.force().hasArea();
  };
  type.typeMeta(PhMeta::PresetCategory, "2D Physics")
      .typeMeta(PhMeta::Description,
                "Moves the Rigid Bodies that come near: draws them in or "
                "drives them off, whirls them round, blows them along or "
                "switches them off. Those with its group in their Force Mask.")
      .readOnlyProperty(
          "hasRadius",
          [hasArea](const C &c) { return hasArea(c, PhFalloffArea::Sphere); })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty(
          "hasBox",
          [hasArea](const C &c) { return hasArea(c, PhFalloffArea::Box); })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("radius", &C::radius, &C::setRadius)
      .meta(PhMeta::EditorVisibleWhen, "hasRadius")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "The circle's.")
      .property("boxSize", &C::boxSize, &C::setBoxSize)
      .meta(PhMeta::EditorVisibleWhen, "hasBox")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "The box's, from side to side.")
      .property("length", &C::length, &C::setLength)
      .meta(PhMeta::EditorVisibleWhen, "isLinear")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How far it is from where there is nothing of it to where there "
            "is all of it, the node in the middle.");
}
