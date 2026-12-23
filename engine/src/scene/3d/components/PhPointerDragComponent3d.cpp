#include "scene/3d/components/PhPointerDragComponent3d.hpp"

#include "core/PhRef.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace {

using Eigen::AngleAxisf;
using Eigen::Quaternionf;
using Eigen::Vector3f;

// How far back the speed it is let go with is measured: long enough that one
// uneven step does not throw it, short enough that one held still is not
// thrown.
constexpr float kSpeedSeconds = 0.05f;
// Slower than this it has come to rest, in metres or radians a second.
constexpr float kRest = 1e-3f;
// A ray lying flatter than this to a plane meets it nowhere useful.
constexpr float kFlat = 0.02f;

Quaternionf rotationAbove(const PhNode3d &node) {
  return node.parent() ? PhTransformf(node.parent()->worldMatrix())
                             .rotation()
                             .toEigen()
                             .normalized()
                       : Quaternionf::Identity();
}

std::optional<Vector3f> onPlane(const PhPointerEvent3d &e, const Vector3f &at,
                                const Vector3f &normal) {
  const Vector3f origin = e.rayOrigin.toEigen();
  const Vector3f way = e.rayDirection.toEigen();
  const float towards = way.dot(normal);
  if (std::abs(towards) < kFlat)
    return std::nullopt;
  const float t = (at - origin).dot(normal) / towards;
  if (t <= 0.0f)
    return std::nullopt;
  return Vector3f(origin + way * t);
}

} // namespace

struct PhPointerDragComponent3d::Impl {
  PhPointerDragMode mode = PhPointerDragMode::Free;
  PhVector3f axis = PhVector3f::UnitY();
  float glide = 0.0f;

  // The pointer that has it.
  std::optional<int> pointer;
  // It was let go, and has yet to be since the last step.
  bool letGo = false;
  // The body this took from the physics.
  PhRef<PhRigidBodyComponent3d> body;
  // The mode and the axis, in the world, it was taken with.
  PhPointerDragMode how = PhPointerDragMode::Free;
  Vector3f along = Vector3f::UnitY();
  // Where it is to be, in the world, and where it was a step ago.
  Vector3f start = Vector3f::Zero();
  Vector3f place = Vector3f::Zero();
  Quaternionf turn = Quaternionf::Identity();
  Vector3f placeBefore = Vector3f::Zero();
  Quaternionf turnBefore = Quaternionf::Identity();
  PhPointerEvent3d last;
  // In the world, a second.
  Vector3f speed = Vector3f::Zero();
  Vector3f spin = Vector3f::Zero();

  // Round its middle, from the last place of the pointer to this one.
  Quaternionf turned(const PhPointerEvent3d &e) const {
    const Vector3f by = e.grabbed.toEigen() - last.grabbed.toEigen();
    const Vector3f pressed = e.pressedAt.toEigen();
    const Vector3f forward = e.forward.toEigen();
    // The surface under the pointer goes with it. One pressed right at its
    // middle -- a thin panel -- has no surface to go by, and turns by how far
    // away it is seen from.
    const float least = 0.1f * (pressed - e.rayOrigin.toEigen()).norm() + 1e-6f;
    if (how == PhPointerDragMode::Turn) {
      const float radius = std::max((pressed - place).norm(), least);
      const Vector3f about = by.cross(forward);
      const float length = about.norm();
      return length > 0.0f
                 ? Quaternionf(AngleAxisf(length / radius, about / length))
                 : Quaternionf::Identity();
    }
    const auto across = [&](const Vector3f &v) {
      return Vector3f(v - along * v.dot(along));
    };
    // Seen from above, the pointer goes round with it; from the side, what
    // faces the camera goes along with the pointer.
    if (std::abs(e.rayDirection.toEigen().dot(along)) > 0.3f &&
        std::abs(last.rayDirection.toEigen().dot(along)) > 0.3f) {
      const auto from = onPlane(last, pressed, along);
      const auto to = onPlane(e, pressed, along);
      if (!from || !to)
        return Quaternionf::Identity();
      const Vector3f a = across(*from - place);
      const Vector3f b = across(*to - place);
      return Quaternionf(
          AngleAxisf(std::atan2(along.dot(a.cross(b)), a.dot(b)), along));
    }
    const Vector3f facing = across(-forward);
    if (facing.norm() < 1e-3f)
      return Quaternionf::Identity();
    const float radius = std::max(across(pressed - place).norm(), least);
    return Quaternionf(AngleAxisf(
        by.dot(along.cross(Vector3f(facing.normalized()))) / radius, along));
  }

  void follow(const PhPointerEvent3d &e) {
    const Vector3f pressed = e.pressedAt.toEigen();
    switch (how) {
    case PhPointerDragMode::Free:
      place = start + e.grabbed.toEigen() - pressed;
      break;
    case PhPointerDragMode::Plane:
      if (const auto at = onPlane(e, pressed, along))
        place = start + *at - pressed;
      break;
    case PhPointerDragMode::Line: {
      // The point of the line that passes nearest to the pointer's ray.
      const Vector3f way = e.rayDirection.toEigen();
      const Vector3f from = pressed - e.rayOrigin.toEigen();
      const float lean = along.dot(way);
      const float open = 1.0f - lean * lean;
      if (open > kFlat * kFlat)
        place =
            start + along * ((lean * way.dot(from) - along.dot(from)) / open);
      break;
    }
    case PhPointerDragMode::Turn:
    case PhPointerDragMode::Spin:
      turn = (turned(e) * turn).normalized();
      break;
    }
    last = e;
  }

  void write(PhNode3d &node) const {
    Eigen::Affine3f above = Eigen::Affine3f::Identity();
    if (node.parent())
      above = Eigen::Affine3f(node.parent()->worldMatrix().toEigen());
    node.transform().setPosition(PhVector3f(Vector3f(above.inverse() * place)));
    node.transform().setRotation(PhQuaternionf(
        Quaternionf((rotationAbove(node).inverse() * turn).normalized())));
  }

  void giveBack() {
    if (auto *rigid = body.get())
      rigid->setPosedFromOutside(false);
    body = {};
  }

  void drop() {
    giveBack();
    pointer.reset();
    letGo = false;
    speed.setZero();
    spin.setZero();
  }
};

PhPointerDragComponent3d::PhPointerDragComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhPointerDragComponent3d::~PhPointerDragComponent3d() = default;

PhPointerDragMode PhPointerDragComponent3d::mode() const { return _impl->mode; }
void PhPointerDragComponent3d::setMode(PhPointerDragMode mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  notifyPropertyChanged("mode");
}

PhVector3f PhPointerDragComponent3d::axis() const { return _impl->axis; }
void PhPointerDragComponent3d::setAxis(const PhVector3f &axis) {
  if (_impl->axis == axis)
    return;
  _impl->axis = axis;
  notifyPropertyChanged("axis");
}

bool PhPointerDragComponent3d::usesAxis() const {
  return _impl->mode == PhPointerDragMode::Plane ||
         _impl->mode == PhPointerDragMode::Line ||
         _impl->mode == PhPointerDragMode::Spin;
}

float PhPointerDragComponent3d::glide() const { return _impl->glide; }
void PhPointerDragComponent3d::setGlide(float seconds) {
  seconds = std::isfinite(seconds) ? std::max(0.0f, seconds) : 0.0f;
  if (_impl->glide == seconds)
    return;
  _impl->glide = seconds;
  notifyPropertyChanged("glide");
}

bool PhPointerDragComponent3d::isHeld() const {
  return _impl->pointer.has_value();
}

void PhPointerDragComponent3d::onPointerDown(const PhPointerEvent3d &event) {
  PhComponent3d::onPointerDown(event);
  Impl &d = *_impl;
  PhNode3d *on = node();
  if (d.pointer || event.button != 0 || !on)
    return;
  d.drop();
  d.pointer = event.pointer;
  d.how = d.mode;
  const Vector3f axis = d.axis.toEigen();
  d.along =
      rotationAbove(*on) * (axis.norm() > 1e-6f ? Vector3f(axis.normalized())
                                                : Vector3f(Vector3f::UnitY()));
  const PhTransformf world(on->worldMatrix());
  d.start = d.place = d.placeBefore = world.position().toEigen();
  d.turn = d.turnBefore = world.rotation().toEigen().normalized();
  d.last = event;
  if (auto *rigid = on->getEnabledComponent<PhRigidBodyComponent3d>();
      rigid && rigid->effectiveMotionType() == PhPhysicsBodyMotion::Dynamic) {
    d.body = PhRef<PhRigidBodyComponent3d>(rigid);
    rigid->setPosedFromOutside(true);
  }
  notifyPropertyChanged("held");
}

void PhPointerDragComponent3d::onPointerMove(const PhPointerEvent3d &event) {
  PhComponent3d::onPointerMove(event);
  if (_impl->pointer == event.pointer && !_impl->letGo)
    _impl->follow(event);
}

void PhPointerDragComponent3d::onPointerUp(const PhPointerEvent3d &event) {
  PhComponent3d::onPointerUp(event);
  if (_impl->pointer != event.pointer || event.button != 0 || _impl->letGo)
    return;
  _impl->follow(event);
  // Let go in the step, after what the physics had under way is in.
  _impl->letGo = true;
}

void PhPointerDragComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  Impl &d = *_impl;
  PhNode3d *on = node();
  const float dt = static_cast<float>(deltaTime);
  if (!on || dt <= 0.0f)
    return;

  if (d.pointer) {
    d.write(*on);
    // A half turn a step is the most that can be told from its other way.
    const AngleAxisf by(
        Quaternionf(d.turn * d.turnBefore.inverse()).normalized());
    // A hand lets go where it last was: that it did not move in this step does
    // not say that it had stopped.
    const bool moved = (d.place - d.placeBefore).norm() > kRest * dt ||
                       by.angle() > kRest * dt;
    if (moved || !d.letGo) {
      const float share = 1.0f - std::exp(-dt / kSpeedSeconds);
      d.speed += ((d.place - d.placeBefore) / dt - d.speed) * share;
      d.spin += (by.axis() * by.angle() / dt - d.spin) * share;
    }
    d.placeBefore = d.place;
    d.turnBefore = d.turn;
    if (!d.letGo)
      return;
    d.letGo = false;
    d.pointer.reset();
    if (auto *rigid = d.body.get()) {
      rigid->setLinearVelocity(PhVector3f(d.speed));
      rigid->setAngularVelocity(PhVector3f(d.spin));
      d.drop();
    } else if (d.glide <= 0.0f) {
      d.drop();
    }
    notifyPropertyChanged("held");
    return;
  }

  if (d.speed.norm() < kRest && d.spin.norm() < kRest)
    return;
  // From where it is: something else may have moved it since.
  const PhTransformf world(on->worldMatrix());
  d.place = world.position().toEigen() + d.speed * dt;
  const float angle = d.spin.norm() * dt;
  d.turn = world.rotation().toEigen().normalized();
  if (angle > 0.0f)
    d.turn = Quaternionf(AngleAxisf(angle, d.spin.normalized())) * d.turn;
  d.write(*on);
  // Down to a hundredth by the time it is over.
  const float left = d.glide > 0.0f ? std::exp(-4.6f * dt / d.glide) : 0.0f;
  d.speed *= left;
  d.spin *= left;
}

void PhPointerDragComponent3d::onStop() {
  _impl->drop();
  PhComponent3d::onStop();
}

void PhPointerDragComponent3d::onUnload() {
  _impl->drop();
  PhComponent3d::onUnload();
}

void PhPointerDragComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->drop();
  PhComponent3d::onEnabledChanged(enabled);
}

PH_REGISTRATION {
  PhEnum<PhPointerDragMode>("PointerDragMode")
      .module("Scene3d")
      .value("Free", PhPointerDragMode::Free)
      .value("Plane", PhPointerDragMode::Plane)
      .value("Line", PhPointerDragMode::Line)
      .value("Turn", PhPointerDragMode::Turn)
      .value("Spin", PhPointerDragMode::Spin);

  using C = PhPointerDragComponent3d;
  PhType<C>("PointerDragComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Kinematics")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Lets a mouse or a finger take hold of the node on the show "
                "and move or turn it. A rigid body is thrown when let go.")
      .property("mode", &C::mode, &C::setMode)
      .meta(PhMeta::Description,
            "Free: moves it, as far from the camera as it was. Plane: across "
            "a plane. Line: along a line. Turn: any way about its middle, "
            "like a globe. Spin: about an axis, like a dial.")
      .property("axis", &C::axis, &C::setAxis)
      .meta(PhMeta::EditorVisibleWhen, "usesAxis")
      .meta(PhMeta::Description,
            "The way the plane faces, the line goes, or what it spins about.")
      .property("glide", &C::glide, &C::setGlide)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it goes on once let go, slowing down. A rigid body goes "
            "on as the physics has it instead.")
      .readOnlyProperty("usesAxis", &C::usesAxis)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("held", &C::isHeld)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Whether somebody has hold of it.");
}
