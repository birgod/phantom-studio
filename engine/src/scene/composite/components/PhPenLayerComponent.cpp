#include "scene/composite/components/PhPenLayerComponent.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "command/node/PhInsertNodeCommand.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "core/PhVectorPath.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "math/PhSpline.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhVectorShape2d.hpp"
#include "scene/PhObjectPreset.hpp"
#include "scene/PhSceneEdits.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerSnapLines.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

static constexpr float kPointPx = 9.0f;
static constexpr float kHandlePx = 6.0f;
static constexpr float kPointHitPx = 9.0f;
static constexpr float kSnapReachPx = 10.0f;
static constexpr float kDragPx = 3.0f; // a press that goes less far is a click
static constexpr float kLineWidthPx = 1.5f;
static constexpr float kThinLinePx = 1.0f;
static constexpr float kOutlineTolerancePx = 0.25f;

// Of an open path that is new: there would be nothing to see of it without.
static constexpr float kNewLineWidth = 4.0f;

static const PhColor kLineColor{0.2f, 0.9f, 0.6f, 0.9f};
static const PhColor kNextLineColor{0.2f, 0.9f, 0.6f, 0.5f};
static const PhColor kPointColor{0.2f, 0.9f, 0.6f, 1.0f};
static const PhColor kHotColor{1.0f, 1.0f, 1.0f, 1.0f};
static const PhColor kLastColor{1.0f, 0.9f, 0.2f, 1.0f};

namespace {

using Kind = PhShapeLayerComponent::Kind;
using Knots = std::vector<PhSplineKnot2f>;
using PhVectorTransforms::moved;

PhVectorTransform transformOf(const PhMatrix4f &m) {
  return {m(0, 0), m(1, 0), m(0, 1), m(1, 1), m(0, 3), m(1, 3)};
}
PhVector2f turned(const PhVectorTransform &m, const PhVector2f &way) {
  return {m[0] * way.x() + m[2] * way.y(), m[1] * way.x() + m[3] * way.y()};
}
PhSplineKnot2f movedKnot(const PhVectorTransform &m,
                         const PhSplineKnot2f &knot) {
  PhSplineKnot2f made(moved(m, knot.position));
  made.inTangent = turned(m, knot.inTangent);
  made.outTangent = turned(m, knot.outTangent);
  return made;
}

// The same path the other way around.
void turnAround(Knots &knots) {
  std::ranges::reverse(knots);
  for (PhSplineKnot2f &knot : knots)
    std::swap(knot.inTangent, knot.outTangent);
}

bool isStraight(const PhSplineKnot2f &from, const PhSplineKnot2f &to) {
  return from.outTangent.squaredNorm() == 0.0f &&
         to.inTangent.squaredNorm() == 0.0f;
}
bool hasCurves(const Knots &knots, bool closed) {
  for (size_t i = 0; i + 1 < knots.size(); ++i)
    if (!isStraight(knots[i], knots[i + 1]))
      return true;
  return closed && !knots.empty() && !isStraight(knots.back(), knots.front());
}
// Two points have something between them where one of the ways is bent.
bool canClose(const Knots &knots) {
  return knots.size() >= 3 || (knots.size() == 2 && hasCurves(knots, true));
}

PhVectorPath pathOf(const Knots &knots, bool closed) {
  PhVectorPath path;
  if (knots.empty())
    return path;
  const auto go = [&](const PhSplineKnot2f &from, const PhSplineKnot2f &to) {
    if (isStraight(from, to))
      path.lineTo(to.position);
    else
      path.cubicTo(from.position + from.outTangent, to.position + to.inTangent,
                   to.position);
  };
  path.moveTo(knots.front().position);
  for (size_t i = 0; i + 1 < knots.size(); ++i)
    go(knots[i], knots[i + 1]);
  if (closed) {
    go(knots.back(), knots.front());
    path.close();
  }
  return path;
}

PhSpline2f splineOf(Knots knots, bool closed) {
  PhSpline2f spline;
  spline.setInterpolation(hasCurves(knots, closed)
                              ? PhSplineInterpolation::Bezier
                              : PhSplineInterpolation::Linear);
  spline.setClosed(closed);
  spline.setKnots(std::move(knots));
  // One around something has three points at least.
  while (closed && spline.knotCount() < 3)
    spline.splitSegment(0, 0.5f);
  return spline;
}

// The nearest of the eight ways, as far along it as `way` goes.
PhVector2f stepped(const PhVector2f &way) {
  constexpr float kStep = std::numbers::pi_v<float> / 4.0f;
  const float angle = std::round(std::atan2(way.y(), way.x()) / kStep) * kStep;
  const PhVector2f along(std::cos(angle), std::sin(angle));
  return along * way.dot(along);
}

} // namespace

struct PhPenLayerComponent::Impl {
  // What the button that is held does.
  enum class Grip {
    None,
    Point, // pulls the handles out of the point it made
    Last,  // the one handle of the last point, for the way on
    Close, // the handles of the first point, the path being closed
  };

  // In the world, or in the frame of the layer that is gone on with: that may
  // move meanwhile, and its points are to stay as they are. The last one is
  // where the path goes on, so it may be turned around.
  Knots knots;
  std::string layerId; // of a new one: none
  size_t kept = 0;     // of the points, those the layer has
  bool isTurned = false;
  std::atomic<bool> drawing{false};

  std::string continued;
  std::string drawn;

  Grip grip = Grip::None;
  bool dragged = false;
  bool justPickedUp = false;
  PhVector2f pressedAt; // in the view
  PhSplineKnot2f pressed;

  struct Mouse {
    PhVector2f at;
    uint32_t modifiers = 0;
  };
  std::optional<Mouse> mouse; // while it is over the view

  PhPrimitiveBatch lines;
  PhPrimitiveBatch points;

  void reset() {
    knots.clear();
    layerId.clear();
    kept = 0;
    isTurned = false;
    grip = Grip::None;
    drawing = false;
  }

  // The layer with an open path that can be taken up, or null.
  static PhLayer *openPath(PhSceneComposite &scene, const std::string &id) {
    auto *layer = id.empty()
                      ? nullptr
                      : dynamic_cast<PhLayer *>(scene.findObjectById(id));
    const auto *shape =
        layer ? layer->getComponent<PhShapeLayerComponent>() : nullptr;
    const bool is = shape && shape->kind() == Kind::Path && !shape->closed() &&
                    shape->vectorShape().pointCount() >= 2 &&
                    layer->isActiveInHierarchy() &&
                    !layer->isLockedInHierarchy();
    return is ? layer : nullptr;
  }

  // From where the points are to the world; nothing once their layer is gone,
  // or is no longer what it was.
  std::optional<PhVectorTransform> toWorld(PhSceneComposite &scene) const {
    if (layerId.empty())
      return PhVectorTransforms::kIdentity;
    const PhLayer *layer = openPath(scene, layerId);
    if (!layer || layer->getComponent<PhShapeLayerComponent>()
                          ->vectorShape()
                          .pointCount() != kept)
      return std::nullopt;
    const PhVectorTransform places = transformOf(layer->renderMatrix());
    return PhVectorTransforms::inverted(places) ? std::optional(places)
                                                : std::nullopt;
  }

  static bool isOn(const PhSceneComposite &scene, const PhVector2f &world,
                   const PhVector2f &mouse) {
    return PhVector2f(scene.worldToViewport(world) - mouse).norm() <=
           kPointHitPx;
  }
  bool isOnKnot(const PhSceneComposite &scene, const PhVectorTransform &places,
                const PhSplineKnot2f &knot, const PhVector2f &at) const {
    return isOn(scene, moved(places, knot.position), at);
  }
  // Which end of a path the mouse is on: 0, 1 for its last, or -1.
  static int endUnder(const PhSceneComposite &scene, const PhLayer &layer,
                      const PhVector2f &mouse) {
    const PhVectorShape2d &path =
        layer.getComponent<PhShapeLayerComponent>()->vectorShape();
    const PhVectorTransform places = transformOf(layer.renderMatrix());
    const auto at = [&](size_t i) {
      return moved(places, path.point(static_cast<int>(i)));
    };
    if (isOn(scene, at(path.pointCount() - 1), mouse))
      return 1;
    return isOn(scene, at(0), mouse) ? 0 : -1;
  }

  // Where a point goes that is made now, in the world.
  PhVector2f target(const PhSceneComposite &scene,
                    const PhVectorTransform &places, const Mouse &by) const {
    const PhVector2f world = scene.viewportToWorld(by.at.x(), by.at.y());
    if (by.modifiers & PhModShift && !knots.empty()) {
      const PhVector2f from = moved(places, knots.back().position);
      return from + stepped(world - from);
    }
    return by.modifiers & PhModAlt
               ? world
               : phSnapToLayerLines(scene, {}, world, kSnapReachPx);
  }
};

PhPenLayerComponent::PhPenLayerComponent() : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhPenLayerComponent::~PhPenLayerComponent() = default;

bool PhPenLayerComponent::isDrawing() const { return _impl->drawing; }

void PhPenLayerComponent::setContinued(std::string layerId) {
  _impl->continued = std::move(layerId);
}

std::string PhPenLayerComponent::takeDrawn() {
  return std::exchange(_impl->drawn, {});
}

void PhPenLayerComponent::leave() { _impl->mouse.reset(); }

void PhPenLayerComponent::onStop() {
  _impl->lines.invalidate();
  _impl->points.invalidate();
}

PhSceneComposite *PhPenLayerComponent::sceneComposite() const {
  auto *node = layer();
  return node ? dynamic_cast<PhSceneComposite *>(node->scene()) : nullptr;
}

bool PhPenLayerComponent::onEvent(const PhEvent &event) {
  if (const auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (const auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  return false;
}

bool PhPenLayerComponent::onMouseButton(const PhMouseButtonEvent &e) {
  auto *scene = sceneComposite();
  if (e.button != PhMouseButtonEvent::Button::Left || !scene)
    return false;
  const PhVector2f at(e.x, e.y);
  _impl->mouse = Impl::Mouse{at, e.modifiers};
  if (e.action == PhMouseButtonEvent::Action::Press) {
    press(at, e.modifiers);
    return true;
  }
  if (_impl->grip == Impl::Grip::None)
    return false;
  const auto grip = std::exchange(_impl->grip, Impl::Grip::None);
  if (grip == Impl::Grip::Close)
    commit(true);
  else if (grip == Impl::Grip::Last && !_impl->dragged && !_impl->justPickedUp)
    _impl->knots.back().outTangent = {0.0f, 0.0f};
  return true;
}

bool PhPenLayerComponent::pickUp(const PhVector2f &at) {
  PhSceneComposite &scene = *sceneComposite();
  PhLayer *taken = Impl::openPath(scene, _impl->continued);
  const int end = taken ? Impl::endUnder(scene, *taken, at) : -1;
  if (end < 0 ||
      !PhVectorTransforms::inverted(transformOf(taken->renderMatrix())))
    return false;
  PhSpline2f outline =
      taken->getComponent<PhShapeLayerComponent>()->vectorShape().outline();
  outline.toBezier();
  _impl->knots = outline.knots();
  _impl->layerId = _impl->continued;
  _impl->kept = _impl->knots.size();
  _impl->isTurned = end == 0;
  if (_impl->isTurned)
    turnAround(_impl->knots);
  return true;
}

void PhPenLayerComponent::press(const PhVector2f &at, uint32_t modifiers) {
  using Grip = Impl::Grip;
  PhSceneComposite &scene = *sceneComposite();
  auto places = _impl->toWorld(scene);
  if (!places)
    _impl->reset(); // undone, or taken away
  places = places.value_or(PhVectorTransforms::kIdentity);
  Knots &knots = _impl->knots;

  _impl->justPickedUp = knots.empty() && pickUp(at);
  if (_impl->justPickedUp) {
    _impl->grip = Grip::Last;
  } else if (canClose(knots) &&
             _impl->isOnKnot(scene, *places, knots.front(), at)) {
    _impl->grip = Grip::Close;
  } else if (!knots.empty() &&
             _impl->isOnKnot(scene, *places, knots.back(), at)) {
    _impl->grip = Grip::Last;
  } else {
    const PhVector2f world = _impl->target(scene, *places, {at, modifiers});
    knots.emplace_back(moved(*PhVectorTransforms::inverted(*places), world));
    _impl->grip = Grip::Point;
  }
  _impl->pressed = _impl->grip == Grip::Close ? knots.front() : knots.back();
  _impl->pressedAt = at;
  _impl->dragged = false;
  _impl->drawing = true;
}

bool PhPenLayerComponent::onMouseMove(const PhMouseMoveEvent &e) {
  if (!sceneComposite())
    return false;
  const PhVector2f at(e.x, e.y);
  _impl->mouse = Impl::Mouse{at, e.modifiers};
  if (_impl->grip == Impl::Grip::None)
    return false; // the view may be panned meanwhile
  drag(at, e.modifiers);
  return true;
}

void PhPenLayerComponent::drag(const PhVector2f &at, uint32_t modifiers) {
  using Grip = Impl::Grip;
  if (PhVector2f(at - _impl->pressedAt).norm() > kDragPx)
    _impl->dragged = true;
  if (!_impl->dragged)
    return;
  PhSceneComposite &scene = *sceneComposite();
  const auto places = _impl->toWorld(scene);
  if (!places) {
    _impl->reset();
    return;
  }
  const PhVectorTransform back = *PhVectorTransforms::inverted(*places);
  PhSplineKnot2f &knot =
      _impl->grip == Grip::Close ? _impl->knots.front() : _impl->knots.back();
  PhVector2f way(scene.viewportToWorld(at.x(), at.y()) -
                 moved(*places, knot.position));
  if (modifiers & PhModShift)
    way = stepped(way);
  const bool alone = modifiers & PhModAlt;

  if (_impl->grip != Grip::Close) {
    knot.outTangent = turned(back, way);
    if (_impl->grip == Grip::Point && !alone)
      knot.inTangent = turned(back, way * -1.0f);
    return;
  }
  // The way that comes back ends as the mouse pulls it. The one that leaves
  // there goes on from it, as long as it was, if it was bent at all.
  knot.inTangent = turned(back, way * -1.0f);
  knot.outTangent = _impl->pressed.outTangent;
  const float length = turned(*places, knot.outTangent).norm();
  if (const float has = way.norm(); !alone && length > 0.0f && has > 0.0f)
    knot.outTangent = turned(back, way * (length / has));
}

void PhPenLayerComponent::takeBack() {
  if (_impl->knots.size() <= std::max<size_t>(_impl->kept, 1)) {
    _impl->reset();
    return;
  }
  _impl->grip = Impl::Grip::None;
  _impl->knots.pop_back();
}

void PhPenLayerComponent::finish() { commit(false); }

void PhPenLayerComponent::commit(bool closed) {
  auto *scene = sceneComposite();
  if (scene && _impl->toWorld(*scene)) {
    if (!_impl->layerId.empty())
      commitContinued(closed);
    else if (_impl->knots.size() >= 2)
      commitNew(closed);
  }
  _impl->reset();
}

void PhPenLayerComponent::commitContinued(bool closed) {
  if (!closed && _impl->knots.size() == _impl->kept)
    return;
  auto *shape = Impl::openPath(*sceneComposite(), _impl->layerId)
                    ->getComponent<PhShapeLayerComponent>();
  Knots knots = _impl->knots;
  if (_impl->isTurned)
    turnAround(knots);
  const PhVectorShape2d before = shape->vectorShape();
  PhVectorShape2d after = before;
  after.setOutline(splineOf(std::move(knots), closed));
  shape->setVectorShape(after);
  if (auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>())
    commands->execute(std::make_unique<PhSetPropertyCommand>(
        shape, "vectorShape",
        PhVariant(std::make_shared<PhVectorShape2d>(before)),
        PhVariant(std::make_shared<PhVectorShape2d>(after))));
  _impl->drawn = _impl->continued = _impl->layerId;
}

void PhPenLayerComponent::commitNew(bool closed) {
  PhSceneComposite &scene = *sceneComposite();
  PhLayer *parent = scene.canvasFor(_impl->knots.front().position);
  auto toParent =
      parent ? PhVectorTransforms::inverted(transformOf(parent->worldMatrix()))
             : std::nullopt;
  if (!toParent) {
    parent = scene.rootLayer();
    toParent = PhVectorTransforms::kIdentity;
  }
  auto made = phMakePresetNode<PhLayer>("ShapeLayerComponent");
  if (!made)
    return;

  // The layer is as large as the path, and a straight line has one too.
  Knots knots;
  for (const PhSplineKnot2f &knot : _impl->knots)
    knots.push_back(movedKnot(*toParent, knot));
  const auto bounds =
      pathOf(knots, closed).bounds(PhVectorTransforms::kIdentity);
  const PhVector2f middle((bounds->least + bounds->most) * 0.5f);
  const PhVector2f reach(bounds->most - bounds->least);
  const PhVector2f size(std::max(reach.x(), 1.0f), std::max(reach.y(), 1.0f));
  const PhVectorTransform toLayer{1.0f / size.x(),
                                  0.0f,
                                  0.0f,
                                  1.0f / size.y(),
                                  0.5f - middle.x() / size.x(),
                                  0.5f - middle.y() / size.y()};
  for (PhSplineKnot2f &knot : knots)
    knot = movedKnot(toLayer, knot);

  made->setName(phUniqueChildName(parent, "Path"));
  made->setSize(size);
  made->setPosition(middle);
  auto *shape = made->getComponent<PhShapeLayerComponent>();
  PhVectorShape2d path;
  path.setOutline(splineOf(std::move(knots), closed));
  shape->setVectorShape(std::move(path));
  shape->setKind(Kind::Path);
  if (!closed) {
    shape->setLineWidth(kNewLineWidth);
    shape->setLineColor(shape->fillColor());
  }

  PhLayer *layer = made.get();
  const std::string label = "Draw " + layer->name();
  if (auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>())
    commands->execute(
        std::make_unique<PhInsertNodeCommand>(parent, std::move(made), label));
  else
    parent->addChild(std::move(made));
  if (scene.sceneState() == PhScene::SceneState::Running)
    layer->startNode();
  _impl->drawn = _impl->continued = layer->id();
}

void PhPenLayerComponent::renderOverlay(PhGpuCommandBuffer &cb,
                                        const PhMatrix4f &ortho) {
  using Grip = Impl::Grip;
  auto *scene = sceneComposite();
  if (!scene)
    return;
  const auto width = static_cast<float>(scene->viewportWidth());
  const auto height = static_cast<float>(scene->viewportHeight());
  const auto places = _impl->toWorld(*scene);
  if (!places || width <= 0.0f || height <= 0.0f)
    return;

  PhPrimitiveBatch &lines = _impl->lines;
  PhPrimitiveBatch &points = _impl->points;
  for (auto *batch : {&lines, &points}) {
    batch->setDepthFormat(PhGpuTextureFormat::Unknown);
    batch->clear();
  }
  const auto place = [](const PhVector2f &world) {
    return PhVector3f(world.x(), world.y(), 0.0f);
  };
  const float tolerance =
      kOutlineTolerancePx / std::max(scene->viewZoom(), 1e-4f);
  const auto draw = [&](const Knots &knots, bool closed, float widthPx,
                        const PhColor &color) {
    std::vector<PhVector3f> way;
    for (const auto &line :
         pathOf(knots, closed)
             .lines(PhVectorTransforms::kIdentity, tolerance)) {
      way.clear();
      for (const PhVector2f &point : line.points)
        way.push_back(place(point));
      if (way.size() >= 2)
        lines.addPolyline(way.data(), way.size(), widthPx, color, line.closed);
    }
  };

  Knots knots; // in the world
  for (const PhSplineKnot2f &knot : _impl->knots)
    knots.push_back(movedKnot(*places, knot));
  const bool closing = _impl->grip == Grip::Close;
  draw(knots, closing, kLineWidthPx, kLineColor);

  const auto under = [&](const PhSplineKnot2f &knot) {
    return _impl->mouse && Impl::isOn(*scene, knot.position, _impl->mouse->at);
  };
  const bool closes = closing || (_impl->grip == Grip::None &&
                                  canClose(knots) && under(knots.front()));
  if (_impl->mouse && _impl->grip == Grip::None) {
    const PhVector2f target = _impl->target(*scene, *places, *_impl->mouse);
    if (!knots.empty() && (closes || !under(knots.back()))) {
      // The way to where a click would make the next point.
      PhSplineKnot2f next(target);
      if (closes)
        next = knots.front();
      draw({knots.back(), next}, false, kThinLinePx, kNextLineColor);
    } else if (knots.empty()) {
      const PhLayer *open = Impl::openPath(*scene, _impl->continued);
      const int end =
          open ? Impl::endUnder(*scene, *open, _impl->mouse->at) : -1;
      if (end < 0)
        points.addPoint(place(target), kHandlePx, kPointColor);
    }
  }
  if (knots.empty())
    if (const PhLayer *open = Impl::openPath(*scene, _impl->continued)) {
      const PhVectorShape2d &path =
          open->getComponent<PhShapeLayerComponent>()->vectorShape();
      const PhVectorTransform there = transformOf(open->renderMatrix());
      const int end =
          _impl->mouse ? Impl::endUnder(*scene, *open, _impl->mouse->at) : -1;
      const int last = static_cast<int>(path.pointCount()) - 1;
      for (const int i : {0, last})
        points.addPoint(place(moved(there, path.point(i))), kPointPx,
                        end == (i == 0 ? 0 : 1) ? kHotColor : kPointColor);
    }

  if (!knots.empty()) {
    const PhSplineKnot2f &bent = closing ? knots.front() : knots.back();
    for (const PhVector2f &tangent : {bent.inTangent, bent.outTangent}) {
      if (tangent.squaredNorm() == 0.0f)
        continue;
      const PhVector3f at = place(bent.position + tangent);
      lines.addLine(place(bent.position), at, kThinLinePx, kLastColor);
      points.addPoint(at, kHandlePx, kLastColor);
    }
  }
  for (size_t i = 0; i < knots.size(); ++i)
    points.addPoint(place(knots[i].position), kPointPx,
                    i == 0 && closes        ? kHotColor
                    : i + 1 == knots.size() ? kLastColor
                                            : kPointColor);

  lines.flush(cb, ortho, width, height);
  points.flush(cb, ortho, width, height);
}

PH_REGISTRATION {
  PhType<PhPenLayerComponent>("PenLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::EditorOnly);
}
