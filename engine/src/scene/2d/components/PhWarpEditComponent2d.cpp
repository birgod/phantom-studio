#include "PhWarpEditComponent2d.hpp"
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
#include <cmath>
#include <memory>
#include <vector>

static constexpr float kHandlePx = 9.0f;
static constexpr float kHitRadiusPx = 9.0f;
static constexpr float kLineWidthPx = 1.5f;
static constexpr int kLineSubdiv = 12; // samples per grid cell along a line

static const PhColor kLineColor{0.2f, 0.8f, 1.0f, 0.9f};
static const PhColor kHandleColor{0.2f, 0.8f, 1.0f, 1.0f};
static const PhColor kHandleHotColor{1.0f, 0.9f, 0.2f, 1.0f};

struct PhWarpEditComponent2d::Impl {
  PhGpuPrimitiveBatch lineBatch;
  PhGpuPrimitiveBatch handleBatch;

  int hotIndex = -1; // control point under cursor / being dragged
  bool dragging = false;
  PhWarp2d dragStartWarp; // snapshot for the undo command
};

PhWarpEditComponent2d::PhWarpEditComponent2d()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhWarpEditComponent2d::~PhWarpEditComponent2d() = default;

bool PhWarpEditComponent2d::isDragging() const { return _impl->dragging; }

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
    if (hit < 0)
      return false;
    _impl->hotIndex = hit;
    _impl->dragging = true;
    _impl->dragStartWarp = warp->getWarp();
    return true;
  }

  if (e.action == PhMouseButtonEvent::Action::Release && _impl->dragging) {
    _impl->dragging = false;
    auto *cs = PhEngine::getInstance().getSubsystem<PhCommandServer>();
    auto wrap = [](const PhWarp2d &w) {
      return PhVariant(std::make_shared<PhWarp2d>(w));
    };
    const PhVariant oldV = wrap(_impl->dragStartWarp);
    const PhVariant newV = wrap(warp->getWarp());
    if (cs && !PhReflectionArchive::valueEquals(oldV, newV))
      cs->execute(
          std::make_unique<PhSetPropertyCommand>(warp, "warp", oldV, newV));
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

  const int cols = warp->warp().gridCols();
  if (cols <= 0 || _impl->hotIndex < 0)
    return false;
  const int col = _impl->hotIndex % cols;
  const int row = _impl->hotIndex / cols;
  warp->setControlPoint(col, row, viewportToLocal(e.x, e.y));
  return true;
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
    const bool hot = static_cast<int>(i) == _impl->hotIndex;
    handles.addPoint({pts[i].x(), pts[i].y(), 0.0f}, kHandlePx,
                     hot ? kHandleHotColor : kHandleColor);
  }

  lines.flush(cb, viewProjection, vpW, vpH);
  handles.flush(cb, viewProjection, vpW, vpH);
}
