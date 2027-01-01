#include "scene/composite/components/PhWarpEditLayerComponent.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhWarp2d.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhWarpLayerComponent.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

static constexpr float kHandlePx = 9.0f;
static constexpr float kLineWidthPx = 1.5f;
static constexpr int kLineSubdiv = 12; // samples per grid cell along a line

static const PhColor kLineColor{0.2f, 0.8f, 1.0f, 0.9f};
static const PhColor kHandleColor{0.2f, 0.8f, 1.0f, 1.0f};
static const PhColor kHandleHotColor{0.6f, 0.95f, 1.0f, 1.0f};
static const PhColor kHandleSelectedColor{1.0f, 0.9f, 0.2f, 1.0f};

struct PhWarpEditLayerComponent::Impl {
  PhPrimitiveBatch lineBatch;
  PhPrimitiveBatch handleBatch;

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

PhWarpEditLayerComponent::PhWarpEditLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhWarpEditLayerComponent::~PhWarpEditLayerComponent() = default;

bool PhWarpEditLayerComponent::hasTarget() const {
  return warpComponent() != nullptr;
}
bool PhWarpEditLayerComponent::isDragging() const { return _impl->dragging; }
void PhWarpEditLayerComponent::selectPoints(std::vector<int> indices,
                                            bool add) {
  auto &selection = _impl->selection;
  if (!add)
    selection.clear();
  for (int index : indices)
    if (!_impl->isSelected(index))
      selection.push_back(index);
}

bool PhWarpEditLayerComponent::hasSelection() const {
  return !_impl->selection.empty();
}

std::vector<PhVector2f> PhWarpEditLayerComponent::controlPoints() const {
  auto *warp = warpComponent();
  return warp ? warp->warp().controlPoints() : std::vector<PhVector2f>{};
}

size_t PhWarpEditLayerComponent::highlighted() const {
  return static_cast<size_t>(_impl->hotIndex + 1);
}

PhCursorShape PhWarpEditLayerComponent::desiredCursor() const {
  return (_impl->hotIndex >= 0 || _impl->dragging) ? PhCursorShape::Move
                                                   : PhCursorShape::Default;
}

void PhWarpEditLayerComponent::onStop() {
  _impl->lineBatch.invalidate();
  _impl->handleBatch.invalidate();
}

PhWarpLayerComponent *PhWarpEditLayerComponent::warpComponent() const {
  auto *node = layer();
  return node ? node->getComponent<PhWarpLayerComponent>() : nullptr;
}

void PhWarpEditLayerComponent::commitWarp(const PhWarp2d &before,
                                          uint64_t mergeKey) {
  auto *warp = warpComponent();
  if (!warp)
    return;
  auto *cs = PhEngine::instance().findSubsystem<PhCommandServer>();
  auto wrap = [](const PhWarp2d &w) {
    return PhVariant(std::make_shared<PhWarp2d>(w));
  };
  const PhVariant oldV = wrap(before);
  const PhVariant newV = wrap(warp->warp());
  if (cs && !PhReflectionArchive::valueEquals(oldV, newV))
    cs->execute(std::make_unique<PhSetPropertyCommand>(warp, "warp", oldV, newV,
                                                       mergeKey));
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
bool PhWarpEditLayerComponent::onMouseButton(const PhMouseButtonEvent &e) {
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
    _impl->dragStartWarp = warp->warp();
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

bool PhWarpEditLayerComponent::onMouseMove(const PhMouseMoveEvent &e) {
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

  // Snap the anchor point to the lines worth landing on (Alt disables), then
  // move the whole selection by the resulting delta so relative offsets are
  // preserved.
  const auto anchorIt = std::find(_impl->selection.begin(),
                                  _impl->selection.end(), _impl->dragAnchor);
  if (anchorIt != _impl->selection.end()) {
    const size_t a = static_cast<size_t>(anchorIt - _impl->selection.begin());
    const PhVector2f anchorTarget = _impl->dragStartPoints[a] + delta;
    const PhVector2f snapped =
        snapLocalToLines(anchorTarget, e.modifiers & PhModAlt);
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

void PhWarpEditLayerComponent::nudgeSelection(float worldDx, float worldDy) {
  auto *warp = warpComponent();
  if (!warp || _impl->selection.empty())
    return;
  const int cols = warp->warp().gridCols();
  if (cols <= 0)
    return;

  const PhWarp2d before = warp->warp();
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
void PhWarpEditLayerComponent::renderOverlay(PhGpuCommandBuffer &cb,
                                             const PhMatrix4f &ortho) {
  auto *node = layer();
  auto *warp = warpComponent();
  if (!node || !warp)
    return;
  auto *s = static_cast<PhSceneComposite *>(node->scene());
  if (!s)
    return;
  const float vpW = static_cast<float>(s->viewportWidth());
  const float vpH = static_cast<float>(s->viewportHeight());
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
  const PhMatrix4f viewProjection = ortho * node->renderMatrix();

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

PH_REGISTRATION {
  PhType<PhWarpEditLayerComponent>("WarpEditLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::EditorOnly);
}
