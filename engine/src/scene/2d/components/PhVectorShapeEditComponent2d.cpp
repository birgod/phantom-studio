#include "PhVectorShapeEditComponent2d.hpp"
#include "PhCommandServer.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include "PhVectorShape2d.hpp"
#include "PhVectorShapeComponent2d.hpp"
#include "PhNode2d.hpp"
#include "PhReflectionArchive.hpp"
#include "PhScene2d.hpp"
#include "PhSetPropertyCommand.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

static constexpr float kHandlePx = 9.0f;
static constexpr float kHitRadiusPx = 9.0f;
static constexpr float kEdgeHitPx = 7.0f;
static constexpr float kLineWidthPx = 1.5f;

static const PhColor kLineColor{0.2f, 0.9f, 0.6f, 0.9f};
static const PhColor kHandleColor{0.2f, 0.9f, 0.6f, 1.0f};
static const PhColor kHandleHotColor{0.6f, 1.0f, 0.8f, 1.0f};
static const PhColor kHandleSelectedColor{1.0f, 0.9f, 0.2f, 1.0f};

struct PhVectorShapeEditComponent2d::Impl {
  PhGpuPrimitiveBatch lineBatch;
  PhGpuPrimitiveBatch handleBatch;

  std::vector<int> selection;
  int hotIndex = -1;

  bool hoverInside = false;
  bool dragging = false;
  int dragAnchor = -1;
  PhVector2f dragStartMouseLocal;
  PhVector2f pressViewport;
  bool dragMoved = false;
  int pressCollapseIndex = -1;
  std::vector<PhVector2f> dragStartPoints;
  PhVectorShape2d dragStartMask;

  bool isSelected(int i) const {
    return std::find(selection.begin(), selection.end(), i) != selection.end();
  }
};

PhVectorShapeEditComponent2d::PhVectorShapeEditComponent2d()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhVectorShapeEditComponent2d::~PhVectorShapeEditComponent2d() = default;

bool PhVectorShapeEditComponent2d::isDragging() const { return _impl->dragging; }
bool PhVectorShapeEditComponent2d::hasSelection() const {
  return !_impl->selection.empty();
}
PhCursorShape PhVectorShapeEditComponent2d::desiredCursor() const {
  return (_impl->hotIndex >= 0 || _impl->dragging || _impl->hoverInside)
             ? PhCursorShape::Move
             : PhCursorShape::Default;
}

void PhVectorShapeEditComponent2d::onStop() {
  _impl->lineBatch.invalidate();
  _impl->handleBatch.invalidate();
}

PhVectorShapeComponent2d *PhVectorShapeEditComponent2d::maskComponent() const {
  auto *node = getNode();
  return node ? node->getComponent<PhVectorShapeComponent2d>() : nullptr;
}

// Outline points live in [0,1] node-local space, mapped to world by the node
// render matrix (the same convention the warp editor uses).
static PhVector2f transformPoint2d(const PhMatrix4f &m, const PhVector2f &p) {
  return {m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 3),
          m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 3)};
}
static PhVector2f transformVector2d(const PhMatrix4f &m, const PhVector2f &v) {
  return {m(0, 0) * v.x() + m(0, 1) * v.y(), m(1, 0) * v.x() + m(1, 1) * v.y()};
}

PhVector2f
PhVectorShapeEditComponent2d::worldVectorToLocal(const PhVector2f &worldDelta) const {
  auto *node = getNode();
  return node ? transformVector2d(node->getRenderMatrix().inverse(), worldDelta)
              : worldDelta;
}

PhVector2f PhVectorShapeEditComponent2d::localToViewport(const PhVector2f &p) const {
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

PhVector2f PhVectorShapeEditComponent2d::viewportToLocal(float vpX, float vpY) const {
  auto *node = getNode();
  auto *s = node ? static_cast<PhScene2d *>(node->getScene()) : nullptr;
  if (!s)
    return {};
  const PhVector2f world = s->viewportToWorld(vpX, vpY);
  return transformPoint2d(node->getRenderMatrix().inverse(), world);
}

int PhVectorShapeEditComponent2d::hitTest(const PhVector2f &vp) const {
  auto *comp = maskComponent();
  if (!comp)
    return -1;
  const std::vector<PhVector2f> pts = comp->vectorShape().getPoints();
  int best = -1;
  float bestDist = kHitRadiusPx;
  for (size_t i = 0; i < pts.size(); ++i) {
    const PhVector2f h = localToViewport(pts[i]);
    const float d = std::hypot(vp.x() - h.x(), vp.y() - h.y());
    if (d <= bestDist) {
      bestDist = d;
      best = static_cast<int>(i);
    }
  }
  return best;
}

int PhVectorShapeEditComponent2d::hitEdge(const PhVector2f &vp,
                                   PhVector2f &localOut) const {
  auto *comp = maskComponent();
  if (!comp)
    return -1;
  const std::vector<PhVector2f> pts = comp->vectorShape().getPoints();
  const size_t n = pts.size();
  if (n < 2)
    return -1;
  int best = -1;
  float bestDist = kEdgeHitPx;
  for (size_t i = 0; i < n; ++i) {
    const PhVector2f a = localToViewport(pts[i]);
    const PhVector2f b = localToViewport(pts[(i + 1) % n]);
    const float abx = b.x() - a.x(), aby = b.y() - a.y();
    const float len2 = abx * abx + aby * aby;
    float t = 0.0f;
    if (len2 > 0.0f)
      t = std::clamp(((vp.x() - a.x()) * abx + (vp.y() - a.y()) * aby) / len2,
                     0.0f, 1.0f);
    const float px = a.x() + abx * t, py = a.y() + aby * t;
    const float d = std::hypot(vp.x() - px, vp.y() - py);
    if (d < bestDist) {
      bestDist = d;
      best = static_cast<int>(i) + 1; // insert after point i
    }
  }
  if (best >= 0)
    localOut = viewportToLocal(vp.x(), vp.y());
  return best;
}

bool PhVectorShapeEditComponent2d::containsLocal(const PhVector2f &p) const {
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
        (p.x() <
         (b.x() - a.x()) * (p.y() - a.y()) / (b.y() - a.y()) + a.x()))
      inside = !inside;
  }
  return inside;
}

void PhVectorShapeEditComponent2d::commitMask(const PhVectorShape2d &before,
                                       uint64_t mergeKey) {
  auto *comp = maskComponent();
  if (!comp)
    return;
  auto *cs = PhEngine::getInstance().getSubsystem<PhCommandServer>();
  auto wrap = [](const PhVectorShape2d &m) {
    return PhVariant(std::make_shared<PhVectorShape2d>(m));
  };
  const PhVariant oldV = wrap(before);
  const PhVariant newV = wrap(comp->getVectorShape());
  if (cs && !PhReflectionArchive::valueEquals(oldV, newV))
    cs->execute(std::make_unique<PhSetPropertyCommand>(comp, "vectorShape", oldV, newV,
                                                       mergeKey));
}

bool PhVectorShapeEditComponent2d::onEvent(const PhEvent &event) {
  // A locked node cannot be edited via the overlay handles.
  if (auto *node = getNode(); node && node->isLockedInHierarchy())
    return false;
  if (auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  return false;
}

bool PhVectorShapeEditComponent2d::onMouseButton(const PhMouseButtonEvent &e) {
  if (e.button != PhMouseButtonEvent::Button::Left)
    return false;
  auto *comp = maskComponent();
  if (!comp)
    return false;

  if (e.action == PhMouseButtonEvent::Action::Press) {
    const int hit = hitTest({e.x, e.y});
    const bool ctrl = e.modifiers & PhModCtrl;

    if (hit < 0) {
      // Not on a point: insert one on a nearby edge, else clear & pass through.
      PhVector2f localPt;
      const int insertAt = hitEdge({e.x, e.y}, localPt);
      if (insertAt >= 0) {
        const PhVectorShape2d before = comp->getVectorShape();
        PhVectorShape2d m = before;
        m.insertPoint(insertAt, localPt);
        comp->setVectorShape(m);
        commitMask(before); // "add point" undo step
        _impl->selection = {insertAt};
        _impl->dragAnchor = insertAt;
        _impl->dragging = true;
        _impl->dragMoved = true; // new point follows the cursor immediately
        _impl->pressCollapseIndex = -1;
        _impl->pressViewport = {e.x, e.y};
        _impl->dragStartMask = comp->getVectorShape();
        _impl->dragStartMouseLocal = viewportToLocal(e.x, e.y);
        _impl->dragStartPoints = {comp->vectorShape().point(insertAt)};
        return true;
      }
      // Inside the polygon: select every point and drag the whole shape.
      if (containsLocal(viewportToLocal(e.x, e.y))) {
        const int n = static_cast<int>(comp->vectorShape().pointCount());
        _impl->selection.clear();
        for (int i = 0; i < n; ++i)
          _impl->selection.push_back(i);
        _impl->dragAnchor = 0;
        _impl->dragging = true;
        _impl->dragMoved = false;
        _impl->pressCollapseIndex = -1;
        _impl->pressViewport = {e.x, e.y};
        _impl->dragStartMask = comp->getVectorShape();
        _impl->dragStartMouseLocal = viewportToLocal(e.x, e.y);
        _impl->dragStartPoints = comp->vectorShape().getPoints();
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

    if (!_impl->isSelected(hit)) {
      _impl->selection = {hit};
      _impl->pressCollapseIndex = -1;
    } else {
      // Keep the click-to-collapse dead zone only for a real multi-selection;
      // re-grabbing a single point should move it right away.
      _impl->pressCollapseIndex = _impl->selection.size() > 1 ? hit : -1;
    }
    _impl->dragAnchor = hit;
    _impl->dragging = true;
    // A direct single-point grab enters move mode immediately (no dead zone);
    // a multi-selection member waits so a plain click can collapse to it.
    _impl->dragMoved = _impl->pressCollapseIndex < 0;
    _impl->pressViewport = {e.x, e.y};
    _impl->dragStartMask = comp->getVectorShape();
    _impl->dragStartMouseLocal = viewportToLocal(e.x, e.y);
    _impl->dragStartPoints.clear();
    const auto pts = comp->vectorShape().getPoints();
    for (int idx : _impl->selection)
      _impl->dragStartPoints.push_back(pts[idx]);
    return true;
  }

  if (e.action == PhMouseButtonEvent::Action::Release && _impl->dragging) {
    _impl->dragging = false;
    if (_impl->dragMoved)
      commitMask(_impl->dragStartMask);
    else if (_impl->pressCollapseIndex >= 0)
      _impl->selection = {_impl->pressCollapseIndex};
    _impl->pressCollapseIndex = -1;
    return true;
  }
  return false;
}

bool PhVectorShapeEditComponent2d::onMouseMove(const PhMouseMoveEvent &e) {
  auto *comp = maskComponent();
  if (!comp)
    return false;

  if (!_impl->dragging) {
    _impl->hotIndex = hitTest({e.x, e.y});
    _impl->hoverInside =
        _impl->hotIndex < 0 && containsLocal(viewportToLocal(e.x, e.y));
    return false;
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

  const PhVector2f delta = viewportToLocal(e.x, e.y) - _impl->dragStartMouseLocal;
  PhVectorShape2d m = _impl->dragStartMask;
  for (size_t k = 0; k < _impl->selection.size(); ++k)
    m.setPoint(_impl->selection[k], _impl->dragStartPoints[k] + delta);
  comp->setVectorShape(m);
  return true;
}

void PhVectorShapeEditComponent2d::nudgeSelection(float worldDx, float worldDy) {
  auto *comp = maskComponent();
  if (!comp || _impl->selection.empty())
    return;
  const PhVectorShape2d before = comp->getVectorShape();
  const PhVector2f localDelta = worldVectorToLocal({worldDx, worldDy});
  PhVectorShape2d m = before;
  for (int idx : _impl->selection)
    m.setPoint(idx, m.point(idx) + localDelta);
  comp->setVectorShape(m);
  commitMask(before, 0x4d41534b /* 'MASK' */);
}

void PhVectorShapeEditComponent2d::removeSelection() {
  auto *comp = maskComponent();
  if (!comp || _impl->selection.empty())
    return;
  const PhVectorShape2d before = comp->getVectorShape();
  PhVectorShape2d m = before;
  std::vector<int> idx = _impl->selection;
  std::sort(idx.begin(), idx.end(), std::greater<int>());
  for (int i : idx)
    m.removePoint(i);
  comp->setVectorShape(m);
  _impl->selection.clear();
  _impl->hotIndex = -1;
  commitMask(before);
}

void PhVectorShapeEditComponent2d::renderOverlay(PhGpuCommandBuffer &cb,
                                          const PhMatrix4f &ortho) {
  auto *node = getNode();
  auto *comp = maskComponent();
  if (!node || !comp)
    return;
  auto *s = static_cast<PhScene2d *>(node->getScene());
  if (!s)
    return;
  const float vpW = static_cast<float>(s->getViewportWidth());
  const float vpH = static_cast<float>(s->getViewportHeight());
  if (vpW <= 0 || vpH <= 0)
    return;

  const PhMatrix4f viewProjection = ortho * node->getRenderMatrix();
  _impl->lineBatch.setDepthFormat(PhGpuTextureFormat::Unknown);
  _impl->handleBatch.setDepthFormat(PhGpuTextureFormat::Unknown);

  // Closed outline (sampled so curved interpolations show their real shape).
  const std::vector<PhVector2f> contour = comp->vectorShape().contour();
  auto &lines = _impl->lineBatch;
  lines.clear();
  if (contour.size() >= 2) {
    std::vector<PhVector3f> pts;
    pts.reserve(contour.size());
    for (const auto &p : contour)
      pts.push_back({p.x(), p.y(), 0.0f});
    lines.addPolyline(pts.data(), pts.size(), kLineWidthPx, kLineColor, true);
  }

  // Control-point handles.
  auto &handles = _impl->handleBatch;
  handles.clear();
  const std::vector<PhVector2f> ctrl = comp->vectorShape().getPoints();
  for (size_t i = 0; i < ctrl.size(); ++i) {
    const int idx = static_cast<int>(i);
    PhColor color = kHandleColor;
    if (_impl->isSelected(idx))
      color = kHandleSelectedColor;
    else if (idx == _impl->hotIndex)
      color = kHandleHotColor;
    handles.addPoint({ctrl[i].x(), ctrl[i].y(), 0.0f}, kHandlePx, color);
  }

  lines.flush(cb, viewProjection, vpW, vpH);
  handles.flush(cb, viewProjection, vpW, vpH);
}
