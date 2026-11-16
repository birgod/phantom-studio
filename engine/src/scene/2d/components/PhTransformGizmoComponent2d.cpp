#include "scene/2d/components/PhTransformGizmoComponent2d.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhScene2d.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
// The 3D gizmo's proportions (PhTransformGizmoComponent3d), in units of its
// on-screen span.
constexpr float kSpanPixels = 90.0f;
constexpr float kShaftStart = 0.10f;
constexpr float kShaftEnd = 0.75f;
constexpr float kConeRadius = 0.05f;
constexpr float kCenterRadius = 0.10f;
constexpr float kRingInner = 0.80f;
constexpr float kRingOuter = 0.90f;
constexpr float kOuterRadius = 1.0f;
constexpr float kScaleBoxCenter = 0.9f;
constexpr float kScaleBoxHalf = 0.05f;
constexpr float kPlaneOffset = 0.32f;
constexpr float kPlaneHalf = 0.07f;
constexpr float kAxisReach = 0.18f;

constexpr float kShaftWidth = 3.0f;
constexpr float kRingWidth = 5.0f;
constexpr float kWireWidth = 2.0f;
// How near the rings a press must be, beyond their drawn width, in pixels.
constexpr float kRingSlack = 3.0f;

constexpr float kSnapDegrees = 15.0f;
constexpr float kSnapScale = 0.1f;
constexpr float kMinScale = 0.001f;

// The 3D gizmo's palette: x red, y green, and the xy plane in z's blue.
const PhColor kColorX(0.878f, 0.314f, 0.314f, 1.0f);
const PhColor kColorY(0.376f, 0.753f, 0.314f, 1.0f);
const PhColor kColorZ(0.314f, 0.502f, 0.878f, 1.0f);
const PhColor kColorCenter(0.9f, 0.9f, 0.9f, 1.0f);
const PhColor kColorOuter(0.72f, 0.72f, 0.72f, 1.0f);

PhColor highlighted(const PhColor &c) {
  return c.lerp(PhColor(1.0f, 1.0f, 1.0f, 1.0f), 0.5f);
}

float distanceToSegment(const PhVector2f &p, const PhVector2f &a,
                        const PhVector2f &b) {
  const PhVector2f ab = b - a;
  const float t = std::clamp(
      (p - a).dot(ab) / std::max(ab.squaredNorm(), 1e-6f), 0.0f, 1.0f);
  return (p - (a + ab * t)).norm();
}

PhVector3f v3(const PhVector2f &v) { return {v.x(), v.y(), 0.0f}; }

PhVector2f column(const PhMatrix4f &m, int c) { return {m(0, c), m(1, c)}; }

float snapped(float value, float step) {
  return std::round(value / step) * step;
}

// What a drag has done so far, about where the gizmo stood when it began.
struct Change {
  PhVector2f translation{0.0f, 0.0f};
  float radians = 0.0f;
  PhVector2f scale{1.0f, 1.0f}; // per world axis
};
} // namespace

struct PhTransformGizmoComponent2d::Impl {
  // A node the drag moves, as it was when the drag began. Held by id: the
  // drag spans many events, and the node may go between them.
  struct Target {
    std::string id;
    PhVector2f position;
    float rotation;
    PhVector2f scale;
    PhVector2f worldPosition;
    PhVector2f worldX, worldY; // its axes in the world, unit length
    bool mirrored;             // its parent's frame is a reflection
  };

  std::vector<std::string> selection;
  PhTransformGizmoMode mode = PhTransformGizmoMode::Translate;
  PhTransformGizmo2dHandle hover = PhTransformGizmo2dHandle::None;
  PhTransformGizmo2dHandle pressed = PhTransformGizmo2dHandle::None;
  bool dragging = false;
  // What this drag does: the mode, or a move for the body and the centre.
  PhTransformGizmoMode operation = PhTransformGizmoMode::Translate;
  std::vector<Target> targets;

  // Where the drag began.
  PhVector2f pivot{0.0f, 0.0f};
  PhVector2f startWorld{0.0f, 0.0f};
  float startAngle = 0.0f;
  float lastAngle = 0.0f;
  float turned = 0.0f; // radians, unwrapped
  float shownTurn = 0.0f;
  PhVector2f shownScale{1.0f, 1.0f}; // the stretch so far, drawn on the axes

  std::vector<PhNode2d *> selected(PhNode2d &leader, PhScene2d &scene) const {
    std::vector<PhNode2d *> nodes{&leader};
    for (const auto &id : selection)
      if (auto *node = dynamic_cast<PhNode2d *>(scene.findObjectById(id));
          node && std::ranges::find(nodes, node) == nodes.end())
        nodes.push_back(node);
    return nodes;
  }

  PhVector2f medianOf(PhNode2d &leader, PhScene2d &scene) const {
    const auto nodes = selected(leader, scene);
    PhVector2f sum(0.0f, 0.0f);
    for (const auto *node : nodes)
      sum += node->worldPosition();
    return sum / static_cast<float>(nodes.size());
  }

  void gatherTargets(PhNode2d &leader, PhScene2d &scene);
  void moveTargets(PhScene2d &scene, const Change &change) const;
  void commitTargets(PhScene2d &scene);
};

void PhTransformGizmoComponent2d::Impl::gatherTargets(PhNode2d &leader,
                                                      PhScene2d &scene) {
  targets.clear();
  const auto nodes = selected(leader, scene);
  for (auto *node : nodes) {
    // A node under another that moves is carried by it.
    bool carried = false;
    for (auto *up = node->getParent(); up && !carried; up = up->getParent())
      carried = std::ranges::find(nodes, up) != nodes.end();
    if (carried || node->isTransformLockedInHierarchy())
      continue;
    const PhMatrix4f world = node->getWorldMatrix();
    const PhMatrix4f parent = node->getParent()
                                  ? node->getParent()->getWorldMatrix()
                                  : PhMatrix4f::Identity();
    PhVector2f x = column(world, 0), y = column(world, 1);
    x = x.norm() > 1e-8f ? x.normalized() : PhVector2f(1.0f, 0.0f);
    y = y.norm() > 1e-8f ? y.normalized() : PhVector2f(0.0f, 1.0f);
    targets.push_back(
        {node->getId(), node->position(), node->rotation(), node->scale(),
         node->worldPosition(), x, y,
         parent(0, 0) * parent(1, 1) - parent(0, 1) * parent(1, 0) < 0.0f});
  }
}

void PhTransformGizmoComponent2d::Impl::moveTargets(
    PhScene2d &scene, const Change &change) const {
  const float c = std::cos(change.radians), s = std::sin(change.radians);
  for (const auto &target : targets) {
    auto *node = dynamic_cast<PhNode2d *>(scene.findObjectById(target.id));
    if (!node)
      continue;
    auto *parent = node->getParent();
    auto place = [&](const PhVector2f &world) {
      node->setPosition(parent ? parent->worldToLocal(world) : world);
    };
    const PhVector2f offset = target.worldPosition - pivot;
    switch (operation) {
    case PhTransformGizmoMode::Translate:
      place(target.worldPosition + change.translation);
      break;
    case PhTransformGizmoMode::Rotate: {
      place(pivot + PhVector2f(c * offset.x() - s * offset.y(),
                               s * offset.x() + c * offset.y()));
      const float degrees = rad2deg(change.radians);
      node->setRotation(target.rotation +
                        (target.mirrored ? -degrees : degrees));
      break;
    }
    case PhTransformGizmoMode::Scale: {
      place(pivot + PhVector2f(offset.x() * change.scale.x(),
                               offset.y() * change.scale.y()));
      // Each world axis stretches the node's own axes by how much they lie
      // along it: a turned node follows the world axis without shear, an
      // unturned one scales exactly the axes dragged (as the 3D gizmo does).
      auto stretch = [&](const PhVector2f &axis) {
        return 1.0f + (change.scale.x() - 1.0f) * axis.x() * axis.x() +
               (change.scale.y() - 1.0f) * axis.y() * axis.y();
      };
      auto keepSign = [](float from, float factor) {
        const float v = from * factor;
        return std::abs(v) < kMinScale ? std::copysign(kMinScale, from) : v;
      };
      node->setScale({keepSign(target.scale.x(), stretch(target.worldX)),
                      keepSign(target.scale.y(), stretch(target.worldY))});
      break;
    }
    }
  }
}

void PhTransformGizmoComponent2d::Impl::commitTargets(PhScene2d &scene) {
  auto *cs = PhEngine::getInstance().findSubsystem<PhCommandServer>();
  PhCommandGroupScope group(
      cs, targets.size(),
      operation == PhTransformGizmoMode::Translate ? "Move"
      : operation == PhTransformGizmoMode::Rotate  ? "Rotate"
                                                   : "Scale");
  auto commit = [&](PhNode2d *node, const char *property, PhVariant before,
                    PhVariant after) {
    if (cs && !PhReflectionArchive::valueEquals(before, after))
      cs->execute(std::make_unique<PhSetPropertyCommand>(node, property, before,
                                                         after));
  };
  auto vec2 = [](const PhVector2f &v) {
    return PhVariant(std::make_shared<PhVector2f>(v));
  };
  for (const auto &target : targets) {
    auto *node = dynamic_cast<PhNode2d *>(scene.findObjectById(target.id));
    if (!node || !cs)
      continue;
    // Put it back where it was, so the commands are what move it.
    const PhVector2f position = node->position();
    const float rotation = node->rotation();
    const PhVector2f scale = node->scale();
    node->setPosition(target.position);
    node->setRotation(target.rotation);
    node->setScale(target.scale);
    commit(node, "position", vec2(target.position), vec2(position));
    commit(node, "rotation", PhVariant(target.rotation), PhVariant(rotation));
    commit(node, "scale", vec2(target.scale), vec2(scale));
  }
  targets.clear();
}

PhTransformGizmoComponent2d::PhTransformGizmoComponent2d()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhTransformGizmoComponent2d::~PhTransformGizmoComponent2d() = default;

PhScene2d *PhTransformGizmoComponent2d::scene() const {
  auto *node = getNode();
  return node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr;
}

void PhTransformGizmoComponent2d::setSelection(
    std::vector<std::string> objectIds) {
  _impl->selection = std::move(objectIds);
}

void PhTransformGizmoComponent2d::setMode(PhTransformGizmoMode mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  _impl->hover = PhTransformGizmo2dHandle::None;
}

PhTransformGizmoMode PhTransformGizmoComponent2d::getMode() const {
  return _impl->mode;
}

PhVector2f PhTransformGizmoComponent2d::getPivot() const {
  auto *node = getNode();
  auto *s = scene();
  return node && s ? _impl->medianOf(*node, *s) : PhVector2f(0.0f, 0.0f);
}

bool PhTransformGizmoComponent2d::isDragging() const { return _impl->dragging; }

PhTransformGizmo2dHandle PhTransformGizmoComponent2d::pressedHandle() const {
  return _impl->pressed;
}

void PhTransformGizmoComponent2d::onStop() { _impl->dragging = false; }

PhCursorShape PhTransformGizmoComponent2d::desiredCursor() const {
  const auto handle = _impl->dragging ? _impl->pressed : _impl->hover;
  switch (handle) {
  case PhTransformGizmo2dHandle::None:
    return PhCursorShape::Default;
  case PhTransformGizmo2dHandle::Ring:
    return PhCursorShape::Rotate;
  case PhTransformGizmo2dHandle::X:
    return _impl->mode == PhTransformGizmoMode::Scale ? PhCursorShape::ResizeH
                                                      : PhCursorShape::Move;
  case PhTransformGizmo2dHandle::Y:
    return _impl->mode == PhTransformGizmoMode::Scale ? PhCursorShape::ResizeV
                                                      : PhCursorShape::Move;
  case PhTransformGizmo2dHandle::Plane:
  case PhTransformGizmo2dHandle::Outer:
    return _impl->mode == PhTransformGizmoMode::Scale
               ? PhCursorShape::ResizeNESW
               : PhCursorShape::Move;
  default:
    return PhCursorShape::Move;
  }
}

PhTransformGizmo2dHandle PhTransformGizmoComponent2d::handleAt(float x,
                                                               float y) const {
  using H = PhTransformGizmo2dHandle;
  auto *node = getNode();
  auto *s = scene();
  if (!node || !s || node->isTransformLockedInHierarchy())
    return H::None;
  // The pivot in view pixels (y down); the handles' offsets from it, with
  // screen y flipped so world y is up.
  const PhVector2f pivot = _impl->medianOf(*node, *s);
  const PhVector2f center = s->getViewCenter();
  const float scale = s->getViewScale();
  const PhVector2f at(
      (pivot.x() - center.x()) * scale + s->getViewportWidth() * 0.5f,
      (center.y() - pivot.y()) * scale + s->getViewportHeight() * 0.5f);
  const PhVector2f d(x - at.x(), at.y() - y);
  const float r = d.norm();
  const float span = kSpanPixels;
  auto nearAxis = [&](const PhVector2f &axis, float end) {
    return distanceToSegment(d, axis * (0.05f * span), axis * (end * span)) <=
           kAxisReach * span;
  };
  auto inPlane = [&] {
    return std::abs(d.x() / span - kPlaneOffset) <= kPlaneHalf &&
           std::abs(d.y() / span - kPlaneOffset) <= kPlaneHalf;
  };

  switch (_impl->mode) {
  case PhTransformGizmoMode::Translate: {
    if (r <= kCenterRadius * span + kWireWidth)
      return H::Center;
    // Nearer of the two arrows, as the 3D gizmo takes the nearest axis.
    const float toX = distanceToSegment(d, PhVector2f(0.05f * span, 0.0f),
                                        PhVector2f(1.1f * span, 0.0f));
    const float toY = distanceToSegment(d, PhVector2f(0.0f, 0.05f * span),
                                        PhVector2f(0.0f, 1.1f * span));
    const float reach = kAxisReach * span;
    if (std::min(toX, toY) <= reach && !inPlane())
      return toX <= toY ? H::X : H::Y;
    return inPlane() ? H::Plane : H::None;
  }
  case PhTransformGizmoMode::Rotate:
    if (r >= kRingInner * span - kRingSlack &&
        r <= kRingOuter * span + kRingSlack)
      return H::Ring;
    return H::None;
  case PhTransformGizmoMode::Scale:
    if (inPlane())
      return H::Plane;
    if (nearAxis({1.0f, 0.0f}, kScaleBoxCenter + kScaleBoxHalf))
      return H::X;
    if (nearAxis({0.0f, 1.0f}, kScaleBoxCenter + kScaleBoxHalf))
      return H::Y;
    if (std::abs(r - kOuterRadius * span) <= kRingWidth * 0.5f + kRingSlack)
      return H::Outer;
    return H::None;
  }
  return H::None;
}

void PhTransformGizmoComponent2d::drawGizmo(const PhGizmo2dContext &context) {
  using H = PhTransformGizmo2dHandle;
  auto *node = getNode();
  auto *s = scene();
  if (!node || !s || node->isTransformLockedInHierarchy())
    return;
  auto &batch = context.batch;
  const float unit = kSpanPixels * context.worldPerPixel;
  const PhVector2f o = _impl->medianOf(*node, *s);
  const H lit = _impl->dragging ? _impl->pressed : _impl->hover;
  auto colorOf = [&](H handle, const PhColor &base) {
    return lit == handle ? highlighted(base) : base;
  };
  const PhVector2f ax(1.0f, 0.0f), ay(0.0f, 1.0f);
  auto at = [&](const PhVector2f &local) { return v3(o + local * unit); };
  auto circle = [&](float radius, float width, const PhColor &color) {
    batch.addCircle(v3(o), {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
                    radius * unit, width, color, 64);
  };
  auto plane = [&] {
    const PhColor color = colorOf(H::Plane, kColorZ);
    const float lo = kPlaneOffset - kPlaneHalf, hi = kPlaneOffset + kPlaneHalf;
    const PhVector3f c[4] = {at({lo, lo}), at({hi, lo}), at({hi, hi}),
                             at({lo, hi})};
    const uint16_t index[6] = {0, 1, 2, 0, 2, 3};
    batch.addTriangles(c, 4, index, 6,
                       color.withAlpha(lit == H::Plane ? 0.5f : 0.28f));
    batch.addPolyline(c, 4, kWireWidth, color, true);
  };

  switch (_impl->mode) {
  case PhTransformGizmoMode::Translate:
    for (const auto &[axis, handle, base] :
         {std::tuple{ax, H::X, kColorX}, std::tuple{ay, H::Y, kColorY}}) {
      const PhColor color = colorOf(handle, base);
      batch.addLine(at(axis * kShaftStart), at(axis * kShaftEnd), kShaftWidth,
                    color);
      // The 3D arrow's cone seen from the side.
      const PhVector2f side(-axis.y(), axis.x());
      const PhVector3f head[3] = {at(axis),
                                  at(axis * kShaftEnd + side * kConeRadius),
                                  at(axis * kShaftEnd - side * kConeRadius)};
      const uint16_t index[3] = {0, 1, 2};
      batch.addTriangles(head, 3, index, 3, color);
    }
    plane();
    circle(kCenterRadius, kWireWidth, colorOf(H::Center, kColorCenter));
    break;
  case PhTransformGizmoMode::Rotate: {
    if (_impl->dragging && _impl->operation == PhTransformGizmoMode::Rotate) {
      // The turn so far, swept from where the press was.
      const float sweep = _impl->shownTurn;
      const int steps =
          std::clamp(static_cast<int>(std::abs(sweep) / 0.1f) + 1, 1, 128);
      std::vector<PhVector3f> fan{v3(o)};
      std::vector<uint16_t> index;
      for (int i = 0; i <= steps; ++i) {
        const float a = _impl->startAngle + sweep * i / steps;
        fan.push_back(at(PhVector2f(std::cos(a), std::sin(a)) * kRingInner));
        if (i > 0)
          index.insert(index.end(), {0, static_cast<uint16_t>(i),
                                     static_cast<uint16_t>(i + 1)});
      }
      batch.addTriangles(fan.data(), fan.size(), index.data(), index.size(),
                         kColorZ.withAlpha(0.25f));
      for (const float a : {_impl->startAngle, _impl->startAngle + sweep})
        batch.addLine(v3(o),
                      at(PhVector2f(std::cos(a), std::sin(a)) * kRingInner),
                      kWireWidth, kColorCenter);
    }
    circle((kRingInner + kRingOuter) * 0.5f, kRingWidth,
           colorOf(H::Ring, kColorZ));
    circle(kCenterRadius, kWireWidth, kColorCenter);
    break;
  }
  case PhTransformGizmoMode::Scale: {
    // While stretching, each axis is drawn stretched: its box stays under the
    // cursor.
    const bool stretching =
        _impl->dragging && _impl->operation == PhTransformGizmoMode::Scale;
    const PhVector2f stretch =
        stretching ? _impl->shownScale : PhVector2f(1.0f, 1.0f);
    for (const auto &[axis, handle, base, by] :
         {std::tuple{ax, H::X, kColorX, stretch.x()},
          std::tuple{ay, H::Y, kColorY, stretch.y()}}) {
      const PhColor color = colorOf(handle, base);
      const float end = kScaleBoxCenter * by;
      batch.addLine(at(axis * kShaftStart),
                    at(axis * std::max(kShaftStart, end - kScaleBoxHalf)),
                    kShaftWidth, color);
      const PhVector2f c = axis * end;
      const float h = kScaleBoxHalf;
      const PhVector3f box[4] = {
          at(c + PhVector2f(-h, -h)), at(c + PhVector2f(h, -h)),
          at(c + PhVector2f(h, h)), at(c + PhVector2f(-h, h))};
      const uint16_t index[6] = {0, 1, 2, 0, 2, 3};
      batch.addTriangles(box, 4, index, 6, color);
    }
    plane();
    circle(kOuterRadius, kRingWidth, colorOf(H::Outer, kColorOuter));
    circle(kCenterRadius, kWireWidth, kColorCenter);
    break;
  }
  }
}

bool PhTransformGizmoComponent2d::onEvent(const PhEvent &event) {
  using H = PhTransformGizmo2dHandle;
  auto *node = getNode();
  auto *s = scene();
  if (!node || !s)
    return false;

  if (auto *e = std::get_if<PhMouseMoveEvent>(&event)) {
    if (!_impl->dragging) {
      _impl->hover = handleAt(e->x, e->y);
      return false;
    }
    const bool snap = (e->modifiers & PhModCtrl) != 0;
    const PhVector2f world = s->viewportToWorld(e->x, e->y);
    const H handle = _impl->pressed;
    Change change;
    switch (_impl->operation) {
    case PhTransformGizmoMode::Translate:
      change.translation = world - _impl->startWorld;
      if (handle == H::X)
        change.translation.y() = 0.0f;
      else if (handle == H::Y)
        change.translation.x() = 0.0f;
      break;
    case PhTransformGizmoMode::Rotate: {
      const PhVector2f d = world - _impl->pivot;
      const float angle = std::atan2(d.y(), d.x());
      float delta = angle - _impl->lastAngle;
      if (delta > std::numbers::pi_v<float>)
        delta -= 2.0f * std::numbers::pi_v<float>;
      else if (delta < -std::numbers::pi_v<float>)
        delta += 2.0f * std::numbers::pi_v<float>;
      _impl->lastAngle = angle;
      _impl->turned += delta;
      change.radians =
          snap ? deg2rad(snapped(rad2deg(_impl->turned), kSnapDegrees))
               : _impl->turned;
      _impl->shownTurn = change.radians;
      break;
    }
    case PhTransformGizmoMode::Scale: {
      // The cursor's distance from the pivot over the press's: the handle
      // stays under the cursor.
      const PhVector2f from = _impl->startWorld - _impl->pivot;
      const PhVector2f to = world - _impl->pivot;
      auto ratio = [](float a, float b) {
        return std::abs(b) > 1e-6f ? a / b : 1.0f;
      };
      float factor = handle == H::X   ? ratio(to.x(), from.x())
                     : handle == H::Y ? ratio(to.y(), from.y())
                                      : ratio(to.norm(), from.norm());
      if (snap)
        factor = std::max(kSnapScale, snapped(factor, kSnapScale));
      factor = std::max(kMinScale, factor);
      if (handle != H::Y)
        change.scale.x() = factor;
      if (handle != H::X)
        change.scale.y() = factor;
      _impl->shownScale = change.scale;
      break;
    }
    }
    _impl->moveTargets(*s, change);
    return true;
  }

  auto *e = std::get_if<PhMouseButtonEvent>(&event);
  if (!e || e->button != PhMouseButtonEvent::Button::Left)
    return false;

  if (e->action == PhMouseButtonEvent::Action::Press) {
    if (e->modifiers & (PhModAlt | PhModShift | PhModCtrl))
      return false;
    H handle = handleAt(e->x, e->y);
    const PhVector2f world = s->viewportToWorld(e->x, e->y);
    if (handle == H::None && !node->isTransformLockedInHierarchy()) {
      // The body of anything selected moves the selection.
      if (auto *hit = s->pickNode(world);
          hit && std::ranges::find(_impl->selection, hit->getId()) !=
                     _impl->selection.end())
        handle = H::Body;
    }
    _impl->pressed = handle;
    if (handle == H::None)
      return false;
    _impl->dragging = true;
    _impl->operation = handle == H::Body || handle == H::Center
                           ? PhTransformGizmoMode::Translate
                           : _impl->mode;
    _impl->pivot = _impl->medianOf(*node, *s);
    _impl->startWorld = world;
    const PhVector2f d = world - _impl->pivot;
    _impl->startAngle = _impl->lastAngle = std::atan2(d.y(), d.x());
    _impl->turned = _impl->shownTurn = 0.0f;
    _impl->shownScale = PhVector2f(1.0f, 1.0f);
    _impl->gatherTargets(*node, *s);
    return true;
  }

  if (!_impl->dragging)
    return false;
  _impl->dragging = false;
  _impl->commitTargets(*s);
  return true;
}

PH_REGISTRATION {
  PhType<PhTransformGizmoComponent2d>("TransformGizmoComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::EditorOnly, true);
}
