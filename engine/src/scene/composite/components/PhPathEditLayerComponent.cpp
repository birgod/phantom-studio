#include "scene/composite/components/PhPathEditLayerComponent.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "command/property/PhEditPathCommand.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhVectorShape2d.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

static constexpr float kPointPx = 9.0f;
static constexpr float kHandlePx = 6.0f;
static constexpr float kHandleHitPx = 9.0f;
static constexpr float kEdgeHitPx = 7.0f;
static constexpr float kLineWidthPx = 1.5f;
static constexpr float kHandleLinePx = 1.0f;
static constexpr float kOutlineTolerancePx = 0.25f;
static constexpr int kEdgeSteps = 32; // straight pieces a curve is hit by

static const PhColor kLineColor{0.2f, 0.9f, 0.6f, 0.9f};
static const PhColor kHandleColor{0.2f, 0.9f, 0.6f, 1.0f};
static const PhColor kHandleHotColor{0.6f, 1.0f, 0.8f, 1.0f};
static const PhColor kHandleSelectedColor{1.0f, 0.9f, 0.2f, 1.0f};

namespace {

// One of the two handles of a point.
struct Handle {
  int knot = -1;
  bool out = false; // towards the next point

  bool operator==(const Handle &) const = default;
};

PhVector2f &tangentOf(PhSplineKnot2f &knot, bool out) {
  return out ? knot.outTangent : knot.inTangent;
}

PhVectorShape2d asBezier(PhVectorShape2d shape) {
  PhSpline2f outline = shape.outline();
  outline.toBezier();
  shape.setOutline(std::move(outline));
  return shape;
}

} // namespace

struct PhPathEditLayerComponent::Impl {
  PhPrimitiveBatch outlineBatch; // in world space, the others in the layer's
  PhPrimitiveBatch stemBatch;
  PhPrimitiveBatch pointBatch;

  std::vector<int> selection;
  int hotIndex = -1;
  Handle hotHandle;

  bool hoverInside = false;
  bool dragging = false;
  int dragAnchor = -1;
  PhVector2f dragStartMouseLocal;
  PhVector2f pressViewport;
  bool dragMoved = false;
  int pressCollapseIndex = -1;
  std::vector<PhVector2f> dragStartPoints;
  PhVectorShape2d dragStartMask;
  PhVectorShape2d undoMask; // what undoing the drag goes back to
  Handle dragHandle;        // no knot: the points are dragged
  bool pressInserted = false;
  bool clickInserted = false; // so did the press before

  bool isSelected(int i) const {
    return std::find(selection.begin(), selection.end(), i) != selection.end();
  }

  // Undoing may have taken points away.
  void dropGonePoints(size_t count) {
    std::erase_if(selection,
                  [count](int i) { return i < 0 || size_t(i) >= count; });
    if (hotIndex >= static_cast<int>(count))
      hotIndex = -1;
  }

  // Those there are to see: of the selected points, where the curve bends.
  // `bezier` is the shape as one.
  std::vector<Handle> handles(const PhVectorShape2d &bezier) const {
    std::vector<Handle> shown;
    const auto &knots = bezier.outline().knots();
    const int last = static_cast<int>(knots.size()) - 1;
    for (int i : selection) {
      if (i < 0 || i > last)
        continue;
      const PhSplineKnot2f &knot = knots[static_cast<size_t>(i)];
      // The ends of an open outline have nothing on their other side.
      if ((bezier.closed() || i > 0) && knot.inTangent.squaredNorm() > 0.0f)
        shown.push_back({i, false});
      if ((bezier.closed() || i < last) && knot.outTangent.squaredNorm() > 0.0f)
        shown.push_back({i, true});
    }
    return shown;
  }
};

PhPathEditLayerComponent::PhPathEditLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhPathEditLayerComponent::~PhPathEditLayerComponent() = default;

bool PhPathEditLayerComponent::hasTarget() const {
  return maskComponent() != nullptr;
}
bool PhPathEditLayerComponent::isDragging() const { return _impl->dragging; }
void PhPathEditLayerComponent::selectPoints(std::vector<int> indices,
                                            bool add) {
  auto &selection = _impl->selection;
  if (!add)
    selection.clear();
  for (int index : indices)
    if (!_impl->isSelected(index))
      selection.push_back(index);
}

bool PhPathEditLayerComponent::hasSelection() const {
  return !_impl->selection.empty();
}

std::vector<PhVector2f> PhPathEditLayerComponent::controlPoints() const {
  auto *comp = maskComponent();
  return comp ? comp->vectorShape().points() : std::vector<PhVector2f>{};
}
size_t PhPathEditLayerComponent::highlighted() const {
  // A point, or one of the two handles of a knot.
  const auto one = [](int index, size_t which) {
    return static_cast<size_t>(index) * 3 + which;
  };
  if (_impl->hotIndex >= 0)
    return one(_impl->hotIndex, 1);
  const auto &handle = _impl->hotHandle;
  return handle.knot >= 0 ? one(handle.knot, handle.out ? 2 : 3) : 0;
}

PhCursorShape PhPathEditLayerComponent::desiredCursor() const {
  return (_impl->hotIndex >= 0 || _impl->hotHandle.knot >= 0 ||
          _impl->dragging || _impl->hoverInside)
             ? PhCursorShape::Move
             : PhCursorShape::Default;
}

void PhPathEditLayerComponent::onStop() {
  _impl->outlineBatch.invalidate();
  _impl->stemBatch.invalidate();
  _impl->pointBatch.invalidate();
}

PhShapeLayerComponent *PhPathEditLayerComponent::maskComponent() const {
  auto *node = layer();
  auto *shape = node ? node->getComponent<PhShapeLayerComponent>() : nullptr;
  return shape && shape->kind() == PhShapeLayerComponent::Kind::Path ? shape
                                                                     : nullptr;
}

int PhPathEditLayerComponent::hitEdge(const PhVector2f &vp, float &at) const {
  auto *comp = maskComponent();
  if (!comp)
    return -1;
  const PhSpline2f &outline = comp->vectorShape().outline();
  const int steps =
      outline.interpolation() == PhSplineInterpolation::Linear ? 1 : kEdgeSteps;
  int best = -1;
  float bestDist = kEdgeHitPx;
  for (int i = 0; i < outline.segmentCount(); ++i) {
    PhVector2f a = localToViewport(outline.evaluateSegment(i, 0.0f));
    for (int step = 0; step < steps; ++step) {
      const PhVector2f b = localToViewport(outline.evaluateSegment(
          i, static_cast<float>(step + 1) / static_cast<float>(steps)));
      const PhVector2f ab(b - a);
      const float len2 = ab.squaredNorm();
      const float t =
          len2 > 0.0f
              ? std::clamp(PhVector2f(vp - a).dot(ab) / len2, 0.0f, 1.0f)
              : 0.0f;
      const float d = PhVector2f(a + ab * t - vp).norm();
      if (d < bestDist) {
        bestDist = d;
        best = i;
        at = (static_cast<float>(step) + t) / static_cast<float>(steps);
      }
      a = b;
    }
  }
  return best;
}

bool PhPathEditLayerComponent::containsLocal(const PhVector2f &p) const {
  auto *comp = maskComponent();
  if (!comp)
    return false;
  const std::vector<PhVector2f> poly = comp->vectorShape().contour();
  const size_t n = poly.size();
  if (n < 3)
    return false;
  bool inside = false;
  for (size_t i = 0, j = n - 1; i < n; j = i++) {
    const PhVector2f &a = poly[i];
    const PhVector2f &b = poly[j];
    if (((a.y() > p.y()) != (b.y() > p.y())) &&
        (p.x() < (b.x() - a.x()) * (p.y() - a.y()) / (b.y() - a.y()) + a.x()))
      inside = !inside;
  }
  return inside;
}

void PhPathEditLayerComponent::commitMask(const PhVectorShape2d &before,
                                          uint64_t mergeKey) {
  auto *comp = maskComponent();
  if (!comp)
    return;
  const auto wrap = [](const PhVectorShape2d &m) {
    return PhVariant(std::make_shared<PhVectorShape2d>(m));
  };
  auto *cs = PhEngine::instance().findSubsystem<PhCommandServer>();
  if (cs && !PhReflectionArchive::valueEquals(wrap(before),
                                              wrap(comp->vectorShape())))
    cs->execute(std::make_unique<PhEditPathCommand>(*comp, before, mergeKey));
}

void PhPathEditLayerComponent::updateHot(const PhVector2f &vp) {
  _impl->hotIndex = hitTest(vp);
  _impl->hotHandle = {};
  auto *comp = maskComponent();
  if (!comp || _impl->selection.empty())
    return;
  const PhVectorShape2d bezier = asBezier(comp->vectorShape());
  // A handle over a point is taken where it is the nearer one.
  float best = kHandleHitPx;
  if (_impl->hotIndex >= 0)
    best =
        PhVector2f(localToViewport(bezier.point(_impl->hotIndex)) - vp).norm();
  for (const Handle &handle : _impl->handles(bezier)) {
    PhSplineKnot2f knot = bezier.outline().knots()[size_t(handle.knot)];
    const PhVector2f at(knot.position + tangentOf(knot, handle.out));
    if (const float d = PhVector2f(localToViewport(at) - vp).norm(); d < best) {
      best = d;
      _impl->hotHandle = handle;
      _impl->hotIndex = -1;
    }
  }
}

bool PhPathEditLayerComponent::onMouseButton(const PhMouseButtonEvent &e) {
  if (e.button != PhMouseButtonEvent::Button::Left)
    return false;
  auto *comp = maskComponent();
  if (!comp)
    return false;

  const PhVector2f mouse(e.x, e.y);
  if (e.action == PhMouseButtonEvent::Action::Press) {
    _impl->dropGonePoints(comp->vectorShape().pointCount());
    _impl->clickInserted = std::exchange(_impl->pressInserted, false);
    updateHot(mouse);
    const int hit = _impl->hotIndex;
    const bool ctrl = e.modifiers & PhModCtrl;

    const auto beginDrag = [&](int anchor) {
      _impl->dragging = true;
      _impl->dragMoved = false;
      _impl->dragAnchor = anchor;
      _impl->dragHandle = {};
      _impl->pressCollapseIndex = -1;
      _impl->pressViewport = mouse;
      _impl->dragStartMask = comp->vectorShape();
      _impl->undoMask = _impl->dragStartMask;
      _impl->dragStartMouseLocal = viewportToLocal(e.x, e.y);
      _impl->dragStartPoints.clear();
      for (int idx : _impl->selection)
        _impl->dragStartPoints.push_back(_impl->dragStartMask.point(idx));
    };

    if (_impl->hotHandle.knot >= 0 && !ctrl) {
      beginDrag(_impl->hotHandle.knot);
      _impl->dragHandle = _impl->hotHandle;
      return true;
    }

    if (hit < 0) {
      // Not on a point: insert one on a nearby edge, else clear & pass through.
      float at = 0.0f;
      if (const int edge = hitEdge(mouse, at); edge >= 0) {
        const PhVectorShape2d before = comp->vectorShape();
        PhVectorShape2d m = before;
        PhSpline2f outline = m.outline();
        outline.splitSegment(edge, at);
        m.setOutline(std::move(outline));
        comp->setVectorShape(std::move(m));
        _impl->selection = {edge + 1};
        beginDrag(edge + 1);
        // The point and where it is dragged to are one step.
        _impl->undoMask = before;
        _impl->pressInserted = true;
        return true;
      }
      // Inside the polygon: select every point and drag the whole shape.
      if (containsLocal(viewportToLocal(e.x, e.y))) {
        const int n = static_cast<int>(comp->vectorShape().pointCount());
        _impl->selection.clear();
        for (int i = 0; i < n; ++i)
          _impl->selection.push_back(i);
        beginDrag(0);
        return true;
      }
      if (!ctrl)
        _impl->selection.clear();
      return false;
    }

    if (ctrl) {
      auto &sel = _impl->selection;
      if (auto it = std::find(sel.begin(), sel.end(), hit); it != sel.end())
        sel.erase(it);
      else
        sel.push_back(hit);
      return true;
    }

    const bool selected = _impl->isSelected(hit);
    if (!selected)
      _impl->selection = {hit};
    beginDrag(hit);
    // Keep the click-to-collapse dead zone only for a real multi-selection;
    // re-grabbing a single point should move it right away.
    if (selected && _impl->selection.size() > 1)
      _impl->pressCollapseIndex = hit;
    // A direct single-point grab enters move mode immediately (no dead zone);
    // a multi-selection member waits so a plain click can collapse to it.
    _impl->dragMoved = _impl->pressCollapseIndex < 0;
    return true;
  }

  if (e.action == PhMouseButtonEvent::Action::Release && _impl->dragging) {
    _impl->dragging = false;
    _impl->dragHandle = {};
    if (_impl->dragMoved || _impl->pressInserted)
      commitMask(_impl->undoMask);
    else if (_impl->pressCollapseIndex >= 0)
      _impl->selection = {_impl->pressCollapseIndex};
    _impl->pressCollapseIndex = -1;
    return true;
  }
  return false;
}

bool PhPathEditLayerComponent::onDoubleClick(const PhVector2f &viewportMouse) {
  auto *comp = maskComponent();
  const int hit = hitTest(viewportMouse);
  if (!comp || hit < 0)
    return false;
  // The press of the second click drags nothing: its release would put the
  // point back as it was, or be a step of its own.
  _impl->dragAnchor = -1;
  _impl->dragHandle = {};
  _impl->dragMoved = false;
  _impl->pressCollapseIndex = -1;
  // One that the first of the two clicks has made stays as it was made.
  if (_impl->clickInserted)
    return true;
  const PhVectorShape2d before = comp->vectorShape();
  PhVectorShape2d m = before;
  PhSpline2f outline = m.outline();
  outline.setSmooth(hit, !outline.isSmooth(hit));
  m.setOutline(std::move(outline));
  comp->setVectorShape(std::move(m));
  commitMask(before);
  _impl->selection = {hit};
  updateHot(viewportMouse);
  return true;
}

void PhPathEditLayerComponent::dragHandle(const PhVector2f &localDelta,
                                          bool alone) {
  auto *comp = maskComponent();
  PhVectorShape2d m = asBezier(_impl->dragStartMask);
  const Handle handle = _impl->dragHandle;
  auto knots = m.knots();
  if (!comp || handle.knot < 0 || size_t(handle.knot) >= knots.size())
    return;
  PhSplineKnot2f &knot = knots[static_cast<size_t>(handle.knot)];
  PhVector2f &pulled = tangentOf(knot, handle.out);
  PhVector2f &other = tangentOf(knot, !handle.out);
  const bool smooth = m.outline().isSmooth(handle.knot);
  pulled += localDelta;
  if (smooth && !alone) {
    // Opposite as it is seen, and as long as it was: a layer is seldom as wide
    // as it is high.
    const PhVector2f from = localToWorld(knot.position);
    const PhVector2f along(localToWorld(knot.position + pulled) - from);
    const float length =
        PhVector2f(localToWorld(knot.position + other) - from).norm();
    if (const float has = along.norm(); has > 0.0f)
      other = worldVectorToLocal(along * (-length / has));
  }
  m.setKnots(std::move(knots));
  comp->setVectorShape(std::move(m));
}

bool PhPathEditLayerComponent::onMouseMove(const PhMouseMoveEvent &e) {
  auto *comp = maskComponent();
  if (!comp)
    return false;

  if (!_impl->dragging) {
    updateHot({e.x, e.y});
    _impl->hoverInside = _impl->hotIndex < 0 && _impl->hotHandle.knot < 0 &&
                         containsLocal(viewportToLocal(e.x, e.y));
    return false;
  }
  if (_impl->dragHandle.knot >= 0) {
    _impl->dragMoved = true;
    dragHandle(viewportToLocal(e.x, e.y) - _impl->dragStartMouseLocal,
               e.modifiers & PhModAlt);
    return true;
  }
  if (_impl->dragAnchor < 0 || _impl->selection.empty())
    return false;

  if (!_impl->dragMoved) {
    const float mdx = e.x - _impl->pressViewport.x();
    const float mdy = e.y - _impl->pressViewport.y();
    if (std::hypot(mdx, mdy) > 3.0f)
      _impl->dragMoved = true;
    else
      return true;
  }

  PhVector2f delta = viewportToLocal(e.x, e.y) - _impl->dragStartMouseLocal;

  // Snap the anchor point (Alt disables), then move the whole selection by the
  // resulting delta so the shape keeps its form. Dragging inside the outline
  // anchors on point 0, so the corner the person is carrying is the one that
  // lands -- the same bargain the warp lattice makes.
  const auto anchorIt = std::find(_impl->selection.begin(),
                                  _impl->selection.end(), _impl->dragAnchor);
  if (anchorIt != _impl->selection.end()) {
    const size_t a = static_cast<size_t>(anchorIt - _impl->selection.begin());
    const PhVector2f snapped = snapLocalToLines(
        _impl->dragStartPoints[a] + delta, e.modifiers & PhModAlt);
    delta = snapped - _impl->dragStartPoints[a];
  }

  PhVectorShape2d m = _impl->dragStartMask;
  for (size_t k = 0; k < _impl->selection.size(); ++k)
    m.setPoint(_impl->selection[k], _impl->dragStartPoints[k] + delta);
  comp->setVectorShape(m);
  return true;
}

void PhPathEditLayerComponent::nudgeSelection(float worldDx, float worldDy) {
  auto *comp = maskComponent();
  if (comp)
    _impl->dropGonePoints(comp->vectorShape().pointCount());
  if (!comp || _impl->selection.empty())
    return;
  const PhVectorShape2d before = comp->vectorShape();
  const PhVector2f localDelta = worldVectorToLocal({worldDx, worldDy});
  PhVectorShape2d m = before;
  for (int idx : _impl->selection)
    m.setPoint(idx, m.point(idx) + localDelta);
  comp->setVectorShape(m);
  commitMask(before, 0x4d41534b /* 'MASK' */);
}

void PhPathEditLayerComponent::removeSelection() {
  auto *comp = maskComponent();
  if (!comp || _impl->selection.empty())
    return;
  const PhVectorShape2d before = comp->vectorShape();
  PhVectorShape2d m = before;
  std::vector<int> idx = _impl->selection;
  std::sort(idx.begin(), idx.end(), std::greater<int>());
  for (int i : idx)
    m.removePoint(i);
  comp->setVectorShape(m);
  _impl->selection.clear();
  _impl->hotIndex = -1;
  _impl->hotHandle = {};
  commitMask(before);
}

void PhPathEditLayerComponent::renderOverlay(PhGpuCommandBuffer &cb,
                                             const PhMatrix4f &ortho) {
  auto *node = layer();
  auto *comp = maskComponent();
  if (!node || !comp)
    return;
  auto *s = static_cast<PhSceneComposite *>(node->scene());
  if (!s)
    return;
  const float vpW = static_cast<float>(s->viewportWidth());
  const float vpH = static_cast<float>(s->viewportHeight());
  if (vpW <= 0 || vpH <= 0)
    return;

  const PhMatrix4f viewProjection = ortho * node->renderMatrix();
  for (auto *batch :
       {&_impl->outlineBatch, &_impl->stemBatch, &_impl->pointBatch})
    batch->setDepthFormat(PhGpuTextureFormat::Unknown);

  // The outline as it is drawn, however close the view is.
  const PhMatrix4f &toWorld = node->renderMatrix();
  const PhVectorTransform world{toWorld(0, 0), toWorld(1, 0), toWorld(0, 1),
                                toWorld(1, 1), toWorld(0, 3), toWorld(1, 3)};
  const auto toPoint = [](const PhVector2f &p) {
    return PhVector3f(p.x(), p.y(), 0.0f);
  };
  auto &outline = _impl->outlineBatch;
  outline.clear();
  std::vector<PhVector3f> pts;
  for (const auto &line : comp->vectorShape().path().lines(
           world, kOutlineTolerancePx / std::max(s->viewZoom(), 1e-4f))) {
    pts.clear();
    for (const auto &p : line.points)
      pts.push_back(toPoint(p));
    if (pts.size() >= 2)
      outline.addPolyline(pts.data(), pts.size(), kLineWidthPx, kLineColor,
                          line.closed);
  }

  // Points, and the handles of the selected ones on their stems.
  auto &stems = _impl->stemBatch;
  auto &points = _impl->pointBatch;
  stems.clear();
  points.clear();
  const PhVectorShape2d bezier = asBezier(comp->vectorShape());
  const auto &knots = bezier.outline().knots();
  for (const Handle &handle : _impl->handles(bezier)) {
    PhSplineKnot2f knot = knots[static_cast<size_t>(handle.knot)];
    const PhVector2f at(knot.position + tangentOf(knot, handle.out));
    const bool hot =
        handle == (_impl->dragging ? _impl->dragHandle : _impl->hotHandle);
    stems.addLine(toPoint(knot.position), toPoint(at), kHandleLinePx,
                  kHandleSelectedColor);
    points.addPoint(toPoint(at), kHandlePx,
                    hot ? kHandleHotColor : kHandleSelectedColor);
  }
  for (size_t i = 0; i < knots.size(); ++i) {
    const int idx = static_cast<int>(i);
    PhColor color = kHandleColor;
    if (_impl->isSelected(idx))
      color = kHandleSelectedColor;
    else if (idx == _impl->hotIndex)
      color = kHandleHotColor;
    points.addPoint(toPoint(knots[i].position), kPointPx, color);
  }

  outline.flush(cb, ortho, vpW, vpH);
  stems.flush(cb, viewProjection, vpW, vpH);
  points.flush(cb, viewProjection, vpW, vpH);
}

PH_REGISTRATION {
  PhType<PhPathEditLayerComponent>("PathEditLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::EditorOnly);
}
