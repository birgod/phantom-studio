#include "PhWarpEditComponent2d.hpp"
#include "PhCanvasComponent2d.hpp"
#include "PhCommandServer.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include "PhNode2d.hpp"
#include "PhReflectionArchive.hpp"
#include "PhScene2d.hpp"
#include "PhSetPropertyCommand.hpp"
#include "PhWarp2d.hpp"
#include "PhWarpComponent2d.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

static constexpr float kHandlePx = 9.0f;
static constexpr float kHitRadiusPx = 9.0f;
static constexpr float kLineWidthPx = 1.5f;
static constexpr int kLineSubdiv = 12; // samples per grid cell along a line
static constexpr float kSnapThresholdPx =
    10.0f; // canvas-edge snap, viewport px

static const PhColor kLineColor{0.2f, 0.8f, 1.0f, 0.9f};
static const PhColor kHandleColor{0.2f, 0.8f, 1.0f, 1.0f};
static const PhColor kHandleHotColor{0.6f, 0.95f, 1.0f, 1.0f};
static const PhColor kHandleSelectedColor{1.0f, 0.9f, 0.2f, 1.0f};

struct PhWarpEditComponent2d::Impl {
  PhGpuPrimitiveBatch lineBatch;
  PhGpuPrimitiveBatch handleBatch;

  std::vector<int> selection; // selected control-point grid indices
  int hotIndex = -1;          // control point under the cursor

  bool dragging = false;
  int dragAnchor = -1;            // primary point driving snapping
  PhVector2f dragStartMouseLocal; // mouse in local space at drag start
  PhVector2f pressViewport;       // press position, for click detection
  bool dragMoved = false;         // true once the drag actually moves
  int pressCollapseIndex = -1;    // collapse to this on a no-move click
  std::vector<PhVector2f> dragStartPoints; // start pos of each selected point
  PhWarp2d dragStartWarp;                  // snapshot for the undo command

  bool isSelected(int i) const {
    return std::find(selection.begin(), selection.end(), i) != selection.end();
  }
};

PhWarpEditComponent2d::PhWarpEditComponent2d()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhWarpEditComponent2d::~PhWarpEditComponent2d() = default;

bool PhWarpEditComponent2d::isDragging() const { return _impl->dragging; }
bool PhWarpEditComponent2d::hasSelection() const {
  return !_impl->selection.empty();
}

PhCursorShape PhWarpEditComponent2d::desiredCursor() const {
  return (_impl->hotIndex >= 0 || _impl->dragging) ? PhCursorShape::Move
                                                   : PhCursorShape::Default;
}

void PhWarpEditComponent2d::onStop() {
  _impl->lineBatch.invalidate();
  _impl->handleBatch.invalidate();
}

PhWarpComponent2d *PhWarpEditComponent2d::warpComponent() const {
  auto *node = getNode();
  return node ? node->getComponent<PhWarpComponent2d>() : nullptr;
}

// ---------------------------------------------------------------------------
// Coordinate helpers: control points live in [0,1] node-local space (the same
// frame as the sprite/warp unit quad), mapped to world by the render matrix.
// ---------------------------------------------------------------------------
static PhVector2f transformPoint2d(const PhMatrix4f &m, const PhVector2f &p) {
  return {m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 3),
          m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 3)};
}
static PhVector2f transformVector2d(const PhMatrix4f &m, const PhVector2f &v) {
  return {m(0, 0) * v.x() + m(0, 1) * v.y(), m(1, 0) * v.x() + m(1, 1) * v.y()};
}

PhVector2f PhWarpEditComponent2d::localToWorld(const PhVector2f &p) const {
  auto *node = getNode();
  return node ? transformPoint2d(node->getRenderMatrix(), p) : p;
}

PhVector2f
PhWarpEditComponent2d::worldVectorToLocal(const PhVector2f &worldDelta) const {
  auto *node = getNode();
  return node ? transformVector2d(node->getRenderMatrix().inverse(), worldDelta)
              : worldDelta;
}

PhVector2f PhWarpEditComponent2d::localToViewport(const PhVector2f &p) const {
  auto *node = getNode();
  auto *s = node ? static_cast<PhScene2d *>(node->getScene()) : nullptr;
  if (!s)
    return {};
  const PhVector2f w = transformPoint2d(node->getRenderMatrix(), p);
  const float vpCx = s->getViewportWidth() * 0.5f;
  const float vpCy = s->getViewportHeight() * 0.5f;
  const float z = s->getViewZoom();
  return {w.x() * z + vpCx + s->getViewOffsetX(),
          -w.y() * z + vpCy + s->getViewOffsetY()};
}

PhVector2f PhWarpEditComponent2d::viewportToLocal(float vpX, float vpY) const {
  auto *node = getNode();
  auto *s = node ? static_cast<PhScene2d *>(node->getScene()) : nullptr;
  if (!s)
    return {};
  const PhVector2f world = s->viewportToWorld(vpX, vpY);
  return transformPoint2d(node->getRenderMatrix().inverse(), world);
}

bool PhWarpEditComponent2d::containingCanvasBounds(PhVector2f &min,
                                                   PhVector2f &max) const {
  PhNode2d *canvas = nullptr;
  for (auto *n = getNode() ? getNode()->getParent() : nullptr; n;
       n = n->getParent()) {
    if (n->getComponent<PhCanvasComponent2d>()) {
      canvas = n;
      break;
    }
  }
  if (!canvas)
    return false;

  const auto &sz = canvas->size();
  const auto &piv = canvas->pivot();
  const float l = -piv.x() * sz.x(), r = (1 - piv.x()) * sz.x();
  const float t = -piv.y() * sz.y(), b = (1 - piv.y()) * sz.y();
  const PhMatrix4f w = canvas->getWorldMatrix();
  const PhVector2f corners[4] = {
      transformPoint2d(w, {l, t}), transformPoint2d(w, {r, t}),
      transformPoint2d(w, {r, b}), transformPoint2d(w, {l, b})};
  min = max = corners[0];
  for (const auto &c : corners) {
    min = {std::min(min.x(), c.x()), std::min(min.y(), c.y())};
    max = {std::max(max.x(), c.x()), std::max(max.y(), c.y())};
  }
  return true;
}

PhVector2f PhWarpEditComponent2d::snapLocalToCanvas(const PhVector2f &local,
                                                    bool disableSnap) const {
  auto *node = getNode();
  auto *s = node ? static_cast<PhScene2d *>(node->getScene()) : nullptr;
  PhVector2f cmin, cmax;
  if (disableSnap || !s || !containingCanvasBounds(cmin, cmax))
    return local;

  const float z = std::max(s->getViewZoom(), 1e-4f);
  const float threshold = kSnapThresholdPx / z;
  PhVector2f world = localToWorld(local);
  if (std::abs(world.x() - cmin.x()) <= threshold)
    world.x() = cmin.x();
  else if (std::abs(world.x() - cmax.x()) <= threshold)
    world.x() = cmax.x();
  if (std::abs(world.y() - cmin.y()) <= threshold)
    world.y() = cmin.y();
  else if (std::abs(world.y() - cmax.y()) <= threshold)
    world.y() = cmax.y();
  return transformPoint2d(node->getRenderMatrix().inverse(), world);
}

int PhWarpEditComponent2d::hitTest(const PhVector2f &vp) const {
  auto *warp = warpComponent();
  if (!warp)
    return -1;
  const auto &pts = warp->warp().controlPoints();
  int best = -1;
  float bestDist = kHitRadiusPx;
  for (size_t i = 0; i < pts.size(); ++i) {
    const PhVector2f h = localToViewport(pts[i]);
    const float d = std::sqrt((vp.x() - h.x()) * (vp.x() - h.x()) +
                              (vp.y() - h.y()) * (vp.y() - h.y()));
    if (d <= bestDist) {
      bestDist = d;
      best = static_cast<int>(i);
    }
  }
  return best;
}

void PhWarpEditComponent2d::commitWarp(const PhWarp2d &before,
                                       uint64_t mergeKey) {
  auto *warp = warpComponent();
  if (!warp)
    return;
  auto *cs = PhEngine::getInstance().getSubsystem<PhCommandServer>();
  auto wrap = [](const PhWarp2d &w) {
    return PhVariant(std::make_shared<PhWarp2d>(w));
  };
  const PhVariant oldV = wrap(before);
  const PhVariant newV = wrap(warp->getWarp());
  if (cs && !PhReflectionArchive::valueEquals(oldV, newV))
    cs->execute(std::make_unique<PhSetPropertyCommand>(warp, "warp", oldV, newV,
                                                       mergeKey));
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
bool PhWarpEditComponent2d::onEvent(const PhEvent &event) {
  if (auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  return false;
}

bool PhWarpEditComponent2d::onMouseButton(const PhMouseButtonEvent &e) {
  if (e.button != PhMouseButtonEvent::Button::Left)
    return false;
  auto *warp = warpComponent();
  if (!warp)
    return false;

  if (e.action == PhMouseButtonEvent::Action::Press) {
    const int hit = hitTest({e.x, e.y});
    const bool ctrl = e.modifiers & PhModCtrl;

    if (hit < 0) {
      // Empty click clears the selection (unless extending with Ctrl) and lets
      // the canvas controller / picker handle the event.
      if (!ctrl)
        _impl->selection.clear();
      return false;
    }

    if (ctrl) {
      // Toggle membership; no drag, so multi-selection can be built up.
      auto &sel = _impl->selection;
      if (auto it = std::find(sel.begin(), sel.end(), hit); it != sel.end())
        sel.erase(it);
      else
        sel.push_back(hit);
      return true;
    }

    // Plain press on a point. If it is not already selected, select just it.
    // If it is part of a (possibly multi-) selection, keep the group so it can
    // be dragged together, but remember to collapse to this single point should
    // the press turn out to be a click without a drag.
    if (!_impl->isSelected(hit)) {
      _impl->selection = {hit};
      _impl->pressCollapseIndex = -1;
    } else {
      _impl->pressCollapseIndex = hit;
    }
    _impl->dragAnchor = hit;
    _impl->dragging = true;
    _impl->dragMoved = false;
    _impl->pressViewport = {e.x, e.y};
    _impl->dragStartWarp = warp->getWarp();
    _impl->dragStartMouseLocal = viewportToLocal(e.x, e.y);
    _impl->dragStartPoints.clear();
    for (int idx : _impl->selection)
      _impl->dragStartPoints.push_back(warp->warp().controlPoints()[idx]);
    return true;
  }

  if (e.action == PhMouseButtonEvent::Action::Release && _impl->dragging) {
    _impl->dragging = false;
    if (_impl->dragMoved) {
      commitWarp(_impl->dragStartWarp);
    } else if (_impl->pressCollapseIndex >= 0) {
      // A click (no drag) on a member of a multi-selection collapses to it.
      _impl->selection = {_impl->pressCollapseIndex};
    }
    _impl->pressCollapseIndex = -1;
    return true;
  }
  return false;
}

bool PhWarpEditComponent2d::onMouseMove(const PhMouseMoveEvent &e) {
  auto *warp = warpComponent();
  if (!warp)
    return false;

  if (!_impl->dragging) {
    _impl->hotIndex = hitTest({e.x, e.y});
    return false;
  }
  if (_impl->dragAnchor < 0 || _impl->selection.empty())
    return false;

  // Promote the press to a real drag once the cursor leaves a small dead zone,
  // so a click that barely moves still collapses a multi-selection on release.
  // No control point is moved until then, keeping a plain click side-effect
  // free (no stray sub-pixel offset / undo entry).
  if (!_impl->dragMoved) {
    const float mdx = e.x - _impl->pressViewport.x();
    const float mdy = e.y - _impl->pressViewport.y();
    if (std::sqrt(mdx * mdx + mdy * mdy) > 3.0f)
      _impl->dragMoved = true;
    else
      return true;
  }

  const int cols = warp->warp().gridCols();
  if (cols <= 0)
    return false;

  PhVector2f delta = viewportToLocal(e.x, e.y) - _impl->dragStartMouseLocal;

  // Snap the anchor point to the canvas edges (Alt disables), then move the
  // whole selection by the resulting delta so relative offsets are preserved.
  const auto anchorIt = std::find(_impl->selection.begin(),
                                  _impl->selection.end(), _impl->dragAnchor);
  if (anchorIt != _impl->selection.end()) {
    const size_t a = static_cast<size_t>(anchorIt - _impl->selection.begin());
    const PhVector2f anchorTarget = _impl->dragStartPoints[a] + delta;
    const PhVector2f snapped =
        snapLocalToCanvas(anchorTarget, e.modifiers & PhModAlt);
    delta = snapped - _impl->dragStartPoints[a];
  }

  for (size_t k = 0; k < _impl->selection.size(); ++k) {
    const int idx = _impl->selection[k];
    const int col = idx % cols;
    const int row = idx / cols;
    warp->setControlPoint(col, row, _impl->dragStartPoints[k] + delta);
  }
  return true;
}

void PhWarpEditComponent2d::nudgeSelection(float worldDx, float worldDy) {
  auto *warp = warpComponent();
  if (!warp || _impl->selection.empty())
    return;
  const int cols = warp->warp().gridCols();
  if (cols <= 0)
    return;

  const PhWarp2d before = warp->getWarp();
  const PhVector2f localDelta = worldVectorToLocal({worldDx, worldDy});
  for (int idx : _impl->selection) {
    const int col = idx % cols;
    const int row = idx / cols;
    warp->setControlPoint(col, row,
                          warp->warp().controlPoints()[idx] + localDelta);
  }
  // Merge consecutive arrow-key nudges into a single undo step.
  commitWarp(before, 0x57415250 /* 'WARP' */);
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
void PhWarpEditComponent2d::renderOverlay(PhGpuCommandBuffer &cb,
                                          const PhMatrix4f &ortho) {
  auto *node = getNode();
  auto *warp = warpComponent();
  if (!node || !warp)
    return;
  auto *s = static_cast<PhScene2d *>(node->getScene());
  if (!s)
    return;
  const float vpW = static_cast<float>(s->getViewportWidth());
  const float vpH = static_cast<float>(s->getViewportHeight());
  if (vpW <= 0 || vpH <= 0)
    return;

  const PhWarp2d &w = warp->warp();
  const int cols = w.gridCols();
  const int rows = w.gridRows();
  if (cols < 2 || rows < 2)
    return;

  // Control points and lattice are expressed in [0,1] local space; folding the
  // render matrix into the projection lets us pass them directly. Point/line
  // sizes are viewport pixels, so handles stay screen-constant.
  const PhMatrix4f viewProjection = ortho * node->getRenderMatrix();

  _impl->lineBatch.setDepthFormat(PhGpuTextureFormat::Unknown);
  _impl->handleBatch.setDepthFormat(PhGpuTextureFormat::Unknown);

  auto &lines = _impl->lineBatch;
  lines.clear();
  auto polylineAlong = [&](bool horizontal, int fixed) {
    const int steps = (horizontal ? (cols - 1) : (rows - 1)) * kLineSubdiv;
    std::vector<PhVector3f> pts;
    pts.reserve(steps + 1);
    for (int i = 0; i <= steps; ++i) {
      const float t = static_cast<float>(i) / steps;
      const float fixedT =
          static_cast<float>(fixed) / (horizontal ? (rows - 1) : (cols - 1));
      const PhVector2f p =
          horizontal ? w.evaluate(t, fixedT) : w.evaluate(fixedT, t);
      pts.push_back({p.x(), p.y(), 0.0f});
    }
    lines.addPolyline(pts.data(), pts.size(), kLineWidthPx, kLineColor, false);
  };
  for (int r = 0; r < rows; ++r)
    polylineAlong(true, r);
  for (int c = 0; c < cols; ++c)
    polylineAlong(false, c);

  auto &handles = _impl->handleBatch;
  handles.clear();
  const auto &pts = w.controlPoints();
  for (size_t i = 0; i < pts.size(); ++i) {
    const int idx = static_cast<int>(i);
    PhColor color = kHandleColor;
    if (_impl->isSelected(idx))
      color = kHandleSelectedColor;
    else if (idx == _impl->hotIndex)
      color = kHandleHotColor;
    handles.addPoint({pts[i].x(), pts[i].y(), 0.0f}, kHandlePx, color);
  }

  lines.flush(cb, viewProjection, vpW, vpH);
  handles.flush(cb, viewProjection, vpW, vpH);
}
