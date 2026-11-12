#include "PhMoveGizmoComponent2d.hpp"
#include "PhCommandServer.hpp"
#include "PhEngine.hpp"
#include "PhNode2d.hpp"
#include "PhPrimitiveBatch.hpp"
#include "PhReflection.hpp"
#include "PhReflectionArchive.hpp"
#include "PhScene2d.hpp"
#include "PhSetPropertyCommand.hpp"
#include <algorithm>
#include <cmath>

namespace {
// In view pixels: the arrows' length, the square's half size and how near a
// press must be to take a handle.
constexpr float kArrowLength = 70.0f;
constexpr float kArrowHead = 9.0f;
constexpr float kSquareHalf = 8.0f;
constexpr float kReach = 6.0f;

const PhColor kColorX(0.91f, 0.33f, 0.30f, 1.0f);
const PhColor kColorY(0.40f, 0.75f, 0.42f, 1.0f);
const PhColor kColorFree(0.35f, 0.62f, 0.85f, 0.85f);
const PhColor kColorActive(1.0f, 0.8f, 0.2f, 1.0f);

float distanceToSegment(const PhVector2f &p, const PhVector2f &a,
                        const PhVector2f &b) {
  const PhVector2f ab = b - a;
  const float t = std::clamp(
      (p - a).dot(ab) / std::max(ab.squaredNorm(), 1e-6f), 0.0f, 1.0f);
  return (p - (a + ab * t)).norm();
}
} // namespace

struct PhMoveGizmoComponent2d::Impl {
  std::vector<std::string> selection;
  PhMoveGizmo2dHandle hover = PhMoveGizmo2dHandle::None;
  PhMoveGizmo2dHandle pressed = PhMoveGizmo2dHandle::None;
  bool dragging = false;
  PhVector2f startWorld{0.0f, 0.0f};
  struct Moved {
    std::string id;
    PhVector2f startWorld;
    PhVector2f startLocal;
  };
  std::vector<Moved> moved;
};

PhMoveGizmoComponent2d::PhMoveGizmoComponent2d()
    : _impl(std::make_unique<Impl>()) {}
PhMoveGizmoComponent2d::~PhMoveGizmoComponent2d() = default;

PhScene2d *PhMoveGizmoComponent2d::scene() const {
  auto *node = getNode();
  return node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr;
}

void PhMoveGizmoComponent2d::setSelection(std::vector<std::string> objectIds) {
  _impl->selection = std::move(objectIds);
}

bool PhMoveGizmoComponent2d::isDragging() const { return _impl->dragging; }

PhMoveGizmo2dHandle PhMoveGizmoComponent2d::pressedHandle() const {
  return _impl->pressed;
}

void PhMoveGizmoComponent2d::onStop() { _impl->dragging = false; }

PhMoveGizmo2dHandle PhMoveGizmoComponent2d::handleAt(float x, float y) const {
  auto *node = getNode();
  auto *s = scene();
  if (!node || !s || node->isTransformLockedInHierarchy())
    return PhMoveGizmo2dHandle::None;
  // The gizmo's origin in view pixels (y down).
  const PhVector2f origin = node->worldPosition();
  const PhVector2f center = s->getViewCenter();
  const float scale = s->getViewScale();
  const PhVector2f at(
      (origin.x() - center.x()) * scale + s->getViewportWidth() * 0.5f,
      (center.y() - origin.y()) * scale + s->getViewportHeight() * 0.5f);
  const PhVector2f p(x, y);
  const PhVector2f d = p - at;
  if (std::abs(d.x()) <= kSquareHalf + 1.0f &&
      std::abs(d.y()) <= kSquareHalf + 1.0f)
    return PhMoveGizmo2dHandle::Free;
  if (distanceToSegment(p, at, at + PhVector2f(kArrowLength, 0.0f)) <= kReach)
    return PhMoveGizmo2dHandle::X;
  if (distanceToSegment(p, at, at + PhVector2f(0.0f, -kArrowLength)) <= kReach)
    return PhMoveGizmo2dHandle::Y;
  return PhMoveGizmo2dHandle::None;
}

void PhMoveGizmoComponent2d::drawGizmo(const PhGizmo2dContext &context) {
  auto *node = getNode();
  if (!node || node->isTransformLockedInHierarchy())
    return;
  const float px = context.worldPerPixel;
  const PhVector2f o = node->worldPosition();
  auto colorOf = [this](PhMoveGizmo2dHandle handle, const PhColor &base) {
    const bool lit =
        _impl->dragging ? _impl->pressed == handle : _impl->hover == handle;
    return lit ? kColorActive : base;
  };
  auto v3 = [](const PhVector2f &v) { return PhVector3f(v.x(), v.y(), 0.0f); };
  auto arrow = [&](const PhVector2f &axis, const PhVector2f &side,
                   const PhColor &color) {
    const PhVector2f tip = o + axis * (kArrowLength * px);
    context.batch.addLine(v3(o + axis * (kSquareHalf * px)), v3(tip), 2.0f,
                          color);
    const PhVector2f back = tip - axis * (kArrowHead * 1.6f * px);
    const PhVector3f head[3] = {v3(tip), v3(back + side * (kArrowHead * px)),
                                v3(back - side * (kArrowHead * px))};
    context.batch.addPolyline(head, 3, 2.0f, color, true);
  };
  arrow({1.0f, 0.0f}, {0.0f, 1.0f}, colorOf(PhMoveGizmo2dHandle::X, kColorX));
  arrow({0.0f, 1.0f}, {1.0f, 0.0f}, colorOf(PhMoveGizmo2dHandle::Y, kColorY));
  const float h = kSquareHalf * px;
  const PhVector3f square[4] = {
      v3(o + PhVector2f(-h, -h)), v3(o + PhVector2f(h, -h)),
      v3(o + PhVector2f(h, h)), v3(o + PhVector2f(-h, h))};
  context.batch.addPolyline(
      square, 4, 2.0f, colorOf(PhMoveGizmo2dHandle::Free, kColorFree), true);
}

bool PhMoveGizmoComponent2d::onEvent(const PhEvent &event) {
  auto *node = getNode();
  auto *s = scene();
  if (!node || !s)
    return false;

  if (auto *e = std::get_if<PhMouseMoveEvent>(&event)) {
    if (!_impl->dragging) {
      _impl->hover = handleAt(e->x, e->y);
      return false;
    }
    PhVector2f delta = s->viewportToWorld(e->x, e->y) - _impl->startWorld;
    if (_impl->pressed == PhMoveGizmo2dHandle::X)
      delta.y() = 0.0f;
    else if (_impl->pressed == PhMoveGizmo2dHandle::Y)
      delta.x() = 0.0f;
    // Live while dragging; the step to undo is made on the release.
    for (const auto &moved : _impl->moved)
      if (auto *each = dynamic_cast<PhNode2d *>(s->findObjectById(moved.id))) {
        auto *parent = each->getParent();
        const PhVector2f world = moved.startWorld + delta;
        each->setPosition(parent ? parent->worldToLocal(world) : world);
      }
    return true;
  }

  auto *e = std::get_if<PhMouseButtonEvent>(&event);
  if (!e || e->button != PhMouseButtonEvent::Button::Left)
    return false;

  if (e->action == PhMouseButtonEvent::Action::Press) {
    if (e->modifiers & (PhModAlt | PhModShift | PhModCtrl))
      return false;
    PhMoveGizmo2dHandle handle = handleAt(e->x, e->y);
    if (handle == PhMoveGizmo2dHandle::None) {
      // The body of anything selected moves the selection.
      const PhVector2f world = s->viewportToWorld(e->x, e->y);
      if (auto *hit = s->pickNode(world);
          hit && std::ranges::find(_impl->selection, hit->getId()) !=
                     _impl->selection.end())
        handle = PhMoveGizmo2dHandle::Free;
    }
    _impl->pressed = handle;
    if (handle == PhMoveGizmo2dHandle::None)
      return false;
    _impl->dragging = true;
    _impl->startWorld = s->viewportToWorld(e->x, e->y);
    _impl->moved.clear();
    // What moves: each selected node not under another selected one (that one
    // carries it), and not locked.
    std::vector<PhNode2d *> nodes;
    for (const auto &id : _impl->selection)
      if (auto *each = dynamic_cast<PhNode2d *>(s->findObjectById(id)))
        nodes.push_back(each);
    if (std::ranges::find(nodes, node) == nodes.end())
      nodes.push_back(node);
    for (auto *each : nodes) {
      bool carried = false;
      for (auto *up = each->getParent(); up && !carried; up = up->getParent())
        carried = std::ranges::find(nodes, up) != nodes.end();
      if (carried || each->isTransformLockedInHierarchy())
        continue;
      _impl->moved.push_back(
          {each->getId(), each->worldPosition(), each->position()});
    }
    return true;
  }

  if (!_impl->dragging)
    return false;
  _impl->dragging = false;
  auto *cs = PhEngine::getInstance().getSubsystem<PhCommandServer>();
  if (!cs)
    return true;
  PhCommandGroupScope group(cs, _impl->moved.size(), "Move");
  for (const auto &moved : _impl->moved)
    if (auto *each = dynamic_cast<PhNode2d *>(s->findObjectById(moved.id))) {
      const PhVariant before(std::make_shared<PhVector2f>(moved.startLocal));
      const PhVariant after(std::make_shared<PhVector2f>(each->position()));
      if (!PhReflectionArchive::valueEquals(before, after))
        cs->execute(std::make_unique<PhSetPropertyCommand>(each, "position",
                                                           before, after));
    }
  return true;
}

PH_REGISTRATION {
  PhType<PhMoveGizmoComponent2d>("MoveGizmoComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::EditorOnly, true);
}
