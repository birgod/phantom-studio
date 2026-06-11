#include "PhGizmoComponent2d.hpp"
#include "PhCommandServer.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include "PhNode2d.hpp"
#include "PhReflectionArchive.hpp"
#include "PhScene2d.hpp"
#include "PhSetPropertyCommand.hpp"
#include <cmath>
#include <numbers>

static constexpr float kHandleHalfSize = 5.0f;   // viewport pixels
static constexpr float kRotHandleRadius = 6.0f;  // viewport pixels
static constexpr float kRotHandleOffset = 30.0f; // viewport px above top
static constexpr float kHitRadius = 8.0f;        // viewport pixels
static constexpr float kOutlineThickness = 1.5f; // viewport pixels

static const PhColor kOutlineColor{0.2f, 0.6f, 1.0f, 1.0f};
static const PhColor kHandleColor{1.0f, 1.0f, 1.0f, 1.0f};
static const PhColor kRotColor{0.3f, 1.0f, 0.5f, 1.0f};

// ---------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------
enum class DragMode2d { None, Move, Rotate, Resize };

struct PhGizmoComponent2d::Impl {
  // Outline draws first so the handle squares sit on top of it.
  PhGpuPrimitiveBatch outlineBatch;
  PhGpuPrimitiveBatch handleBatch;

  DragMode2d dragMode = DragMode2d::None;
  GizmoHandle2d resizeHandle = GizmoHandle2d::None;
  GizmoHandle2d highlightHandle = GizmoHandle2d::None;

  // Move
  PhVector2f moveDragStartLocal;
  PhVector2f moveDragStartPos;

  // Rotate
  float rotateDragStartAngle = 0.0f;
  float rotateDragStartNodeRot = 0.0f;
  PhVector2f rotatePivotLocal;

  // Resize
  PhVector2f resizeDragFixedLocal;
  PhVector2f resizeDragStartSize;
  PhVector2f resizeDragStartPos;
  float resizeDragStartRot = 0.0f;
};

PhGizmoComponent2d::PhGizmoComponent2d() : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhGizmoComponent2d::~PhGizmoComponent2d() = default;

bool PhGizmoComponent2d::isDragging() const {
  return _impl->dragMode != DragMode2d::None;
}
GizmoHandle2d PhGizmoComponent2d::getHighlightHandle() const {
  return _impl->highlightHandle;
}

PhCursorShape PhGizmoComponent2d::desiredCursor() const {
  switch (_impl->highlightHandle) {
  case GizmoHandle2d::RotateHandle:
    return PhCursorShape::Rotate;
  case GizmoHandle2d::TL:
  case GizmoHandle2d::BR:
    return PhCursorShape::ResizeNWSE;
  case GizmoHandle2d::TR:
  case GizmoHandle2d::BL:
    return PhCursorShape::ResizeNESW;
  case GizmoHandle2d::TC:
  case GizmoHandle2d::BC:
    return PhCursorShape::ResizeV;
  case GizmoHandle2d::ML:
  case GizmoHandle2d::MR:
    return PhCursorShape::ResizeH;
  case GizmoHandle2d::Body:
    return PhCursorShape::Move;
  default:
    return PhCursorShape::Default;
  }
}

void PhGizmoComponent2d::onStart() {}
void PhGizmoComponent2d::onStop() { invalidateGpu(); }

// ---------------------------------------------------------------------------
// Coordinate helpers
// ---------------------------------------------------------------------------
PhVector2f PhGizmoComponent2d::viewportToCanvas(float vpX, float vpY) const {
  auto *s = static_cast<PhScene2d *>(getNode()->getScene());
  if (!s)
    return {};
  float vpCx = s->getViewportWidth() * 0.5f;
  float vpCy = s->getViewportHeight() * 0.5f;
  float z = s->getViewZoom();
  float ox = s->getViewOffsetX(), oy = s->getViewOffsetY();
  float cx = (vpX - vpCx - ox) / z + s->getCanvasWidth() * 0.5f;
  float cy = -((vpY - vpCy - oy) / z) + s->getCanvasHeight() * 0.5f;
  return {cx, cy};
}

PhVector2f PhGizmoComponent2d::canvasToViewport(float cx, float cy) const {
  auto *s = static_cast<PhScene2d *>(getNode()->getScene());
  if (!s)
    return {};
  float vpCx = s->getViewportWidth() * 0.5f;
  float vpCy = s->getViewportHeight() * 0.5f;
  float z = s->getViewZoom();
  float ox = s->getViewOffsetX(), oy = s->getViewOffsetY();
  float cw2 = s->getCanvasWidth() * 0.5f;
  float ch2 = s->getCanvasHeight() * 0.5f;
  float vx = (cx - cw2) * z + vpCx + ox;
  float vy = -(cy - ch2) * z + vpCy + oy;
  return {vx, vy};
}

PhVector2f PhGizmoComponent2d::rotateLocal(float lx, float ly,
                                           float deg) const {
  float rad = deg * std::numbers::pi_v<float> / 180.0f;
  float c = std::cos(rad), s = std::sin(rad);
  return {lx * c - ly * s, lx * s + ly * c};
}

// ---------------------------------------------------------------------------
// Parent-local conversions
// The gizmo operates in the node's parent frame: a node with no parent (or
// parented to the scene root) keeps the identity frame == canvas space.
// ---------------------------------------------------------------------------
static PhVector2f transformPoint2d(const PhMatrix4f &m, const PhVector2f &p) {
  return {m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 3),
          m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 3)};
}

PhMatrix4f PhGizmoComponent2d::parentWorldMatrix() const {
  auto *node = getNode();
  auto *parent = node ? node->getParent() : nullptr;
  return parent ? parent->getWorldMatrix() : PhMatrix4f::Identity();
}

PhVector2f PhGizmoComponent2d::localToCanvas(const PhVector2f &p) const {
  return transformPoint2d(parentWorldMatrix(), p);
}

PhVector2f PhGizmoComponent2d::canvasToLocal(const PhVector2f &p) const {
  return transformPoint2d(parentWorldMatrix().inverse(), p);
}

PhVector2f PhGizmoComponent2d::viewportToLocal(float vpX, float vpY) const {
  return canvasToLocal(viewportToCanvas(vpX, vpY));
}

PhVector2f PhGizmoComponent2d::localToViewport(const PhVector2f &p) const {
  auto c = localToCanvas(p);
  return canvasToViewport(c.x(), c.y());
}

// ---------------------------------------------------------------------------
// Handle positions
// ---------------------------------------------------------------------------
PhGizmoComponent2d::HandlePositions
PhGizmoComponent2d::computeHandlesLocal() const {
  HandlePositions h;
  auto *node = getNode();
  if (!node)
    return h;
  const auto &pos = node->position();
  const auto &sz = node->size();
  const auto &sc = node->scale();
  const auto &piv = node->pivot();
  float rot = node->rotation();
  float ex = sz.x() * sc.x(), ey = sz.y() * sc.y();
  float l = -piv.x() * ex, r = (1 - piv.x()) * ex;
  float t = -piv.y() * ey, b = (1 - piv.y()) * ey;
  float mx = (l + r) * 0.5f, my = (t + b) * 0.5f;

  auto toLocal = [&](float lx, float ly) -> PhVector2f {
    auto rv = rotateLocal(lx, ly, rot);
    return {pos.x() + rv.x(), pos.y() + rv.y()};
  };

  h.tl = toLocal(l, t);
  h.tc = toLocal(mx, t);
  h.tr = toLocal(r, t);
  h.ml = toLocal(l, my);
  h.mr = toLocal(r, my);
  h.bl = toLocal(l, b);
  h.bc = toLocal(mx, b);
  h.br = toLocal(r, b);

  // Stem length to the rotate knob is constant in viewport px (OBS-style)
  auto *scene = static_cast<PhScene2d *>(node->getScene());
  float zoom = scene ? scene->getViewZoom() : 1.0f;
  if (zoom <= 0.0f)
    zoom = 1.0f;
  h.rot = toLocal(mx, b + kRotHandleOffset / zoom);

  h.valid = true;
  return h;
}

PhGizmoComponent2d::HandlePositions
PhGizmoComponent2d::computeHandlesViewport() const {
  auto hc = computeHandlesLocal();
  if (!hc.valid)
    return {};
  HandlePositions hv;
  auto cvt = [&](const PhVector2f &c) { return localToViewport(c); };
  hv.tl = cvt(hc.tl);
  hv.tc = cvt(hc.tc);
  hv.tr = cvt(hc.tr);
  hv.ml = cvt(hc.ml);
  hv.mr = cvt(hc.mr);
  hv.bl = cvt(hc.bl);
  hv.bc = cvt(hc.bc);
  hv.br = cvt(hc.br);
  hv.rot = cvt(hc.rot);
  hv.valid = true;
  return hv;
}

bool PhGizmoComponent2d::hitHandle(const PhVector2f &vp,
                                   const PhVector2f &h) const {
  float dx = vp.x() - h.x(), dy = vp.y() - h.y();
  return std::sqrt(dx * dx + dy * dy) <= kHitRadius;
}

GizmoHandle2d
PhGizmoComponent2d::hitTestGizmo(const PhVector2f &vpMouse) const {
  auto *node = getNode();
  if (!node)
    return GizmoHandle2d::None;

  auto hv = computeHandlesViewport();
  if (!hv.valid)
    return GizmoHandle2d::None;

  if (hitHandle(vpMouse, hv.rot))
    return GizmoHandle2d::RotateHandle;
  if (hitHandle(vpMouse, hv.tl))
    return GizmoHandle2d::TL;
  if (hitHandle(vpMouse, hv.tr))
    return GizmoHandle2d::TR;
  if (hitHandle(vpMouse, hv.bl))
    return GizmoHandle2d::BL;
  if (hitHandle(vpMouse, hv.br))
    return GizmoHandle2d::BR;
  if (hitHandle(vpMouse, hv.tc))
    return GizmoHandle2d::TC;
  if (hitHandle(vpMouse, hv.bc))
    return GizmoHandle2d::BC;
  if (hitHandle(vpMouse, hv.ml))
    return GizmoHandle2d::ML;
  if (hitHandle(vpMouse, hv.mr))
    return GizmoHandle2d::MR;

  // Body hit test (parent-local space, rotated AABB)
  auto local = viewportToLocal(vpMouse.x(), vpMouse.y());
  const auto &pos = node->position();
  const auto &sz = node->size();
  const auto &sc = node->scale();
  const auto &piv = node->pivot();
  float rot = node->rotation();
  float ex = sz.x() * sc.x(), ey = sz.y() * sc.y();
  float dx = local.x() - pos.x(), dy = local.y() - pos.y();
  float rad = -rot * std::numbers::pi_v<float> / 180.0f;
  float lx = dx * std::cos(rad) - dy * std::sin(rad);
  float ly = dx * std::sin(rad) + dy * std::cos(rad);
  if (lx >= -piv.x() * ex && lx <= (1 - piv.x()) * ex && ly >= -piv.y() * ey &&
      ly <= (1 - piv.y()) * ey)
    return GizmoHandle2d::Body;

  return GizmoHandle2d::None;
}

// ---------------------------------------------------------------------------
// Event handling
// ---------------------------------------------------------------------------
bool PhGizmoComponent2d::onEvent(const PhEvent &event) {
  if (auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  return false;
}

bool PhGizmoComponent2d::onMouseButton(const PhMouseButtonEvent &e) {
  if (e.button != PhMouseButtonEvent::Button::Left)
    return false;
  auto *node = getNode();
  if (!node)
    return false;

  if (e.action == PhMouseButtonEvent::Action::Press) {
    PhVector2f vp{e.x, e.y};
    GizmoHandle2d hit = hitTestGizmo(vp);
    if (hit == GizmoHandle2d::None)
      return false;

    auto local = viewportToLocal(e.x, e.y);

    if (hit == GizmoHandle2d::RotateHandle) {
      _impl->dragMode = DragMode2d::Rotate;
      _impl->rotatePivotLocal = {node->position().x(), node->position().y()};
      float dx = local.x() - _impl->rotatePivotLocal.x();
      float dy = local.y() - _impl->rotatePivotLocal.y();
      _impl->rotateDragStartAngle =
          std::atan2(dy, dx) * 180.0f / std::numbers::pi_v<float>;
      _impl->rotateDragStartNodeRot = node->rotation();
      return true;
    }

    if (hit == GizmoHandle2d::Body) {
      _impl->dragMode = DragMode2d::Move;
      _impl->moveDragStartLocal = local;
      _impl->moveDragStartPos = node->position();
      return true;
    }

    // Resize handle
    _impl->dragMode = DragMode2d::Resize;
    _impl->resizeHandle = hit;
    _impl->resizeDragStartSize = node->size();
    _impl->resizeDragStartPos = node->position();
    _impl->resizeDragStartRot = node->rotation();

    const auto &pos = node->position();
    const auto &sz = node->size();
    const auto &sc = node->scale();
    const auto &piv = node->pivot();
    float ex = sz.x() * sc.x(), ey = sz.y() * sc.y();

    float fixLx = 0, fixLy = 0;
    switch (hit) {
    case GizmoHandle2d::TL:
      fixLx = (1 - piv.x()) * ex;
      fixLy = (1 - piv.y()) * ey;
      break;
    case GizmoHandle2d::TR:
      fixLx = -piv.x() * ex;
      fixLy = (1 - piv.y()) * ey;
      break;
    case GizmoHandle2d::BL:
      fixLx = (1 - piv.x()) * ex;
      fixLy = -piv.y() * ey;
      break;
    case GizmoHandle2d::BR:
      fixLx = -piv.x() * ex;
      fixLy = -piv.y() * ey;
      break;
    case GizmoHandle2d::TC:
      fixLx = 0;
      fixLy = (1 - piv.y()) * ey;
      break;
    case GizmoHandle2d::BC:
      fixLx = 0;
      fixLy = -piv.y() * ey;
      break;
    case GizmoHandle2d::ML:
      fixLx = (1 - piv.x()) * ex;
      fixLy = 0;
      break;
    case GizmoHandle2d::MR:
      fixLx = -piv.x() * ex;
      fixLy = 0;
      break;
    default:
      break;
    }
    auto rv = rotateLocal(fixLx, fixLy, node->rotation());
    _impl->resizeDragFixedLocal = {pos.x() + rv.x(), pos.y() + rv.y()};
    return true;
  }

  if (e.action == PhMouseButtonEvent::Action::Release &&
      _impl->dragMode != DragMode2d::None) {
    auto *cs = PhEngine::getInstance().getSubsystem<PhCommandServer>();
    // Only record a command when the value actually changed (a click without a
    // drag leaves it untouched).
    auto vec2 = [](const PhVector2f &v) {
      return PhVariant(std::make_shared<PhVector2f>(v));
    };
    auto commit = [&](const char *prop, PhVariant oldV, PhVariant newV) {
      if (cs && !PhReflectionArchive::valueEquals(oldV, newV))
        cs->execute(
            std::make_unique<PhSetPropertyCommand>(node, prop, oldV, newV));
    };

    switch (_impl->dragMode) {
    case DragMode2d::Move: {
      PhVector2f finalPos = node->position();
      node->setPosition(_impl->moveDragStartPos);
      commit("position", vec2(_impl->moveDragStartPos), vec2(finalPos));
      break;
    }
    case DragMode2d::Rotate: {
      float finalRot = node->rotation();
      node->setRotation(_impl->rotateDragStartNodeRot);
      commit("rotation", PhVariant(_impl->rotateDragStartNodeRot),
             PhVariant(finalRot));
      break;
    }
    case DragMode2d::Resize: {
      PhVector2f finalSize = node->size();
      PhVector2f finalPos = node->position();
      node->setSize(_impl->resizeDragStartSize);
      node->setPosition(_impl->resizeDragStartPos);
      // Resize moves size and position together; group them into one step.
      const bool sizeChanged = !PhReflectionArchive::valueEquals(
          vec2(_impl->resizeDragStartSize), vec2(finalSize));
      const bool posChanged = !PhReflectionArchive::valueEquals(
          vec2(_impl->resizeDragStartPos), vec2(finalPos));
      if (cs && (sizeChanged || posChanged)) {
        cs->beginGroup("Resize");
        commit("size", vec2(_impl->resizeDragStartSize), vec2(finalSize));
        commit("position", vec2(_impl->resizeDragStartPos), vec2(finalPos));
        cs->endGroup();
      }
      break;
    }
    default:
      break;
    }
    _impl->dragMode = DragMode2d::None;
    _impl->resizeHandle = GizmoHandle2d::None;
    return true;
  }
  return false;
}

bool PhGizmoComponent2d::onMouseMove(const PhMouseMoveEvent &e) {
  if (_impl->dragMode == DragMode2d::None) {
    _impl->highlightHandle = hitTestGizmo({e.x, e.y});
    return false;
  }
  auto *node = getNode();
  if (!node)
    return false;

  auto local = viewportToLocal(e.x, e.y);

  switch (_impl->dragMode) {
  case DragMode2d::Move: {
    PhVector2f delta = local - _impl->moveDragStartLocal;
    node->setPosition(_impl->moveDragStartPos + delta);
    break;
  }
  case DragMode2d::Rotate: {
    float dx = local.x() - _impl->rotatePivotLocal.x();
    float dy = local.y() - _impl->rotatePivotLocal.y();
    float angle = std::atan2(dy, dx) * 180.0f / std::numbers::pi_v<float>;
    node->setRotation(_impl->rotateDragStartNodeRot +
                      (angle - _impl->rotateDragStartAngle));
    break;
  }
  case DragMode2d::Resize:
    applyResize(local.x(), local.y());
    break;
  default:
    break;
  }
  return true;
}

void PhGizmoComponent2d::applyResize(float mx, float my) {
  auto *node = getNode();
  if (!node)
    return;
  float rot = _impl->resizeDragStartRot;
  float rad = -rot * std::numbers::pi_v<float> / 180.0f;
  float cosR = std::cos(rad), sinR = std::sin(rad);
  float fx = _impl->resizeDragFixedLocal.x(),
        fy = _impl->resizeDragFixedLocal.y();
  float dcx = mx - fx, dcy = my - fy;
  float localW = dcx * cosR - dcy * sinR;
  float localH = dcx * sinR + dcy * cosR;

  const auto &sc = node->scale();
  const auto &piv = node->pivot();
  float newEx = 0, newEy = 0;
  switch (_impl->resizeHandle) {
  case GizmoHandle2d::BR:
    newEx = localW;
    newEy = localH;
    break;
  case GizmoHandle2d::TL:
    newEx = -localW;
    newEy = -localH;
    break;
  case GizmoHandle2d::TR:
    newEx = localW;
    newEy = -localH;
    break;
  case GizmoHandle2d::BL:
    newEx = -localW;
    newEy = localH;
    break;
  case GizmoHandle2d::TC:
    newEx = _impl->resizeDragStartSize.x() * sc.x();
    newEy = -localH;
    break;
  case GizmoHandle2d::BC:
    newEx = _impl->resizeDragStartSize.x() * sc.x();
    newEy = localH;
    break;
  case GizmoHandle2d::ML:
    newEx = -localW;
    newEy = _impl->resizeDragStartSize.y() * sc.y();
    break;
  case GizmoHandle2d::MR:
    newEx = localW;
    newEy = _impl->resizeDragStartSize.y() * sc.y();
    break;
  default:
    return;
  }
  float newSzX = std::max(1.0f, newEx / sc.x());
  float newSzY = std::max(1.0f, newEy / sc.y());

  float pivOffLx = 0, pivOffLy = 0;
  switch (_impl->resizeHandle) {
  case GizmoHandle2d::BR:
    pivOffLx = piv.x() * newEx;
    pivOffLy = piv.y() * newEy;
    break;
  case GizmoHandle2d::TL:
    pivOffLx = -(1 - piv.x()) * newEx;
    pivOffLy = -(1 - piv.y()) * newEy;
    break;
  case GizmoHandle2d::TR:
    pivOffLx = piv.x() * newEx;
    pivOffLy = -(1 - piv.y()) * newEy;
    break;
  case GizmoHandle2d::BL:
    pivOffLx = -(1 - piv.x()) * newEx;
    pivOffLy = piv.y() * newEy;
    break;
  case GizmoHandle2d::TC:
    pivOffLx = 0;
    pivOffLy = -(1 - piv.y()) * newEy;
    break;
  case GizmoHandle2d::BC:
    pivOffLx = 0;
    pivOffLy = piv.y() * newEy;
    break;
  case GizmoHandle2d::ML:
    pivOffLx = -(1 - piv.x()) * newEx;
    pivOffLy = 0;
    break;
  case GizmoHandle2d::MR:
    pivOffLx = piv.x() * newEx;
    pivOffLy = 0;
    break;
  default:
    break;
  }
  float cosRev = std::cos(-rad), sinRev = std::sin(-rad);
  float newPosX = fx + pivOffLx * cosRev - pivOffLy * sinRev;
  float newPosY = fy + pivOffLx * sinRev + pivOffLy * cosRev;

  node->setSize({newSzX, newSzY});
  node->setPosition({newPosX, newPosY});
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
void PhGizmoComponent2d::invalidateGpu() {
  _impl->outlineBatch.invalidate();
  _impl->handleBatch.invalidate();
}

void PhGizmoComponent2d::render(PhGpuCommandBuffer &cb,
                                const PhMatrix4f &ortho) {
  auto *node = getNode();
  if (!node)
    return;

  auto *s = static_cast<PhScene2d *>(node->getScene());
  if (!s)
    return;
  float vpW = static_cast<float>(s->getViewportWidth());
  float vpH = static_cast<float>(s->getViewportHeight());
  if (vpW <= 0 || vpH <= 0)
    return;

  float z = s->getViewZoom();
  // Handle half-size in canvas units (constant viewport px); line widths
  // are viewport px natively.
  float hs = kHandleHalfSize / z;
  float rr = kRotHandleRadius / z;

  auto hc = computeHandlesLocal();
  if (!hc.valid)
    return;

  // The viewport pass has no depth attachment.
  _impl->outlineBatch.setDepthFormat(PhGpuTextureFormat::Unknown);
  _impl->handleBatch.setDepthFormat(PhGpuTextureFormat::Unknown);

  // ---- Outline (bounding box) + stem to the rotate handle ----
  auto &outline = _impl->outlineBatch;
  outline.clear();
  const PhVector3f corners[4] = {{hc.tl.x(), hc.tl.y(), 0},
                                 {hc.tr.x(), hc.tr.y(), 0},
                                 {hc.br.x(), hc.br.y(), 0},
                                 {hc.bl.x(), hc.bl.y(), 0}};
  outline.addPolyline(corners, 4, kOutlineThickness, kOutlineColor, true);
  outline.addLine({hc.bc.x(), hc.bc.y(), 0}, {hc.rot.x(), hc.rot.y(), 0},
                  kOutlineThickness, kOutlineColor);

  // ---- Handles (8 squares) + rotate handle circle ----
  auto &handles = _impl->handleBatch;
  handles.clear();
  for (auto &pt : {hc.tl, hc.tc, hc.tr, hc.ml, hc.mr, hc.bl, hc.bc, hc.br}) {
    const PhVector3f quad[4] = {{pt.x() - hs, pt.y() - hs, 0},
                                {pt.x() + hs, pt.y() - hs, 0},
                                {pt.x() + hs, pt.y() + hs, 0},
                                {pt.x() - hs, pt.y() + hs, 0}};
    const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    handles.addTriangles(quad, 4, indices, 6, kHandleColor);
  }
  handles.addCircle2d(hc.rot.x(), hc.rot.y(), rr, kOutlineThickness, kRotColor);

  // Handle geometry is in parent-local space; fold the parent frame into
  // the view projection.
  PhMatrix4f viewProjection = ortho * parentWorldMatrix();
  outline.flush(cb, viewProjection, vpW, vpH);
  handles.flush(cb, viewProjection, vpW, vpH);
}
