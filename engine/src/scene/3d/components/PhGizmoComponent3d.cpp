#include "PhGizmoComponent3d.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhCommandServer.hpp"
#include "PhEngine.hpp"
#include "PhEvent.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include "PhNode3d.hpp"
#include "PhQuaternion.hpp"
#include "PhReflectionArchive.hpp"
#include "PhSetPropertyCommand.hpp"
#include <cmath>
#include <numbers>

// ---------------------------------------------------------------------------
// Constants (same proportions as the original PhGizmoRenderer)
// ---------------------------------------------------------------------------
static constexpr float SHAFT_START = 0.10f;
static constexpr float SHAFT_END = 0.75f;
static constexpr float HEAD_RADIUS = 0.08f;
static constexpr float TOTAL_LENGTH = 1.00f;
static constexpr float CENTER_RADIUS = 0.055f;
static constexpr float RING_INNER_RADIUS = 0.68f;
static constexpr float RING_OUTER_RADIUS = 0.78f;
static constexpr float SCALE_FACTOR = 0.10f;
static constexpr float HIT_RADIUS_LOCAL = 0.18f;

static constexpr float SHAFT_WIDTH_PX = 3.0f;
static constexpr float RING_WIDTH_PX = 6.0f;
static constexpr float WIRE_WIDTH_PX = 2.0f;

static const PhVector3f AXIS_DIRS[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};

static const PhColor AXIS_COLORS[3] = {
    {1.0f, 0.20f, 0.20f, 1.0f},
    {0.20f, 1.0f, 0.20f, 1.0f},
    {0.20f, 0.20f, 1.0f, 1.0f},
};
static const PhColor HIGHLIGHT_COLOR{1.0f, 0.85f, 0.0f, 1.0f};
static const PhColor CENTER_COLOR{0.9f, 0.9f, 0.9f, 1.0f};

static const PhVector3f RING_TANGENT1[3] = {
    {0.0f, 1.0f, 0.0f},
    {-1.0f, 0.0f, 0.0f},
    {1.0f, 0.0f, 0.0f},
};
static const PhVector3f RING_TANGENT2[3] = {
    {0.0f, 0.0f, 1.0f},
    {0.0f, 0.0f, 1.0f},
    {0.0f, 1.0f, 0.0f},
};

// ---------------------------------------------------------------------------
// Hit testing helpers
// ---------------------------------------------------------------------------
static float closestAxisParam(const PhVector3f &rayOrigin,
                              const PhVector3f &rayDir,
                              const PhVector3f &axisOrigin,
                              const PhVector3f &axisDir) {
  PhVector3f w = rayOrigin - axisOrigin;
  float b = axisDir.dot(rayDir);
  float d = axisDir.dot(w);
  float e = rayDir.dot(w);
  float denom = 1.0f - b * b;
  if (std::abs(denom) < 1e-6f)
    return d;
  return (d - b * e) / denom;
}

// ---------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------
struct PhGizmoComponent3d::Impl {
  GizmoMode mode = GizmoMode::Translate;
  int highlightAxis = -1;
  PhCameraComponent3d *camera = nullptr;
  uint32_t viewportWidth = 1;
  uint32_t viewportHeight = 1;

  PhGpuPrimitiveBatch batch;

  // drag state
  int dragAxis = -1;
  PhVector3f dragWorldStart;
  PhVector3f dragNodeStart;
  float dragParamStart = 0.0f;
  PhQuaternionf dragRotStart;
  float dragAngleLast = 0.0f;
  float dragAngleAccum = 0.0f;
  PhVector3f dragScaleStart;
  float dragWorldScale = 1.0f;
};

// ---------------------------------------------------------------------------
// PhGizmoComponent3d
// ---------------------------------------------------------------------------
PhGizmoComponent3d::PhGizmoComponent3d() : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhGizmoComponent3d::~PhGizmoComponent3d() = default;

void PhGizmoComponent3d::setMode(GizmoMode mode) {
  _impl->mode = mode;
  _impl->dragAxis = -1;
}
GizmoMode PhGizmoComponent3d::getMode() const { return _impl->mode; }
bool PhGizmoComponent3d::isDragging() const { return _impl->dragAxis >= 0; }

void PhGizmoComponent3d::setView(PhCameraComponent3d *camera,
                                 uint32_t viewportWidth,
                                 uint32_t viewportHeight) {
  _impl->camera = camera;
  _impl->viewportWidth = viewportWidth;
  _impl->viewportHeight = viewportHeight;
}

PhCursorShape PhGizmoComponent3d::desiredCursor() const {
  int axis = _impl->dragAxis >= 0 ? _impl->dragAxis : _impl->highlightAxis;
  if (axis < 0)
    return PhCursorShape::Default;
  switch (_impl->mode) {
  case GizmoMode::Rotate:
    return PhCursorShape::Rotate;
  case GizmoMode::Scale:
    return PhCursorShape::ResizeH;
  case GizmoMode::Translate:
  default:
    return PhCursorShape::Move;
  }
}

void PhGizmoComponent3d::onStart() {}

void PhGizmoComponent3d::onStop() { invalidateGpu(); }

void PhGizmoComponent3d::invalidateGpu() { _impl->batch.invalidate(); }

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
void PhGizmoComponent3d::render(PhGpuCommandBuffer &cb, const PhMatrix4f &vp,
                                const PhVector3f &cameraPos,
                                float viewportWidth, float viewportHeight) {
  auto *node = getNode();
  if (!node)
    return;
  if (viewportWidth <= 0 || viewportHeight <= 0)
    return;

  PhMatrix4f world = node->getWorldMatrix();
  PhVector3f pos(world(0, 3), world(1, 3), world(2, 3));
  float scale = (cameraPos - pos).norm() * SCALE_FACTOR;

  const int hi = _impl->highlightAxis;
  auto axisColor = [&](int a) {
    return a == hi ? HIGHLIGHT_COLOR : AXIS_COLORS[a];
  };

  auto &batch = _impl->batch;
  batch.clear();

  switch (_impl->mode) {
  case GizmoMode::Translate:
    for (int a = 0; a < 3; a++) {
      const PhVector3f &dir = AXIS_DIRS[a];
      batch.addLine(pos + dir * (SHAFT_START * scale),
                    pos + dir * (SHAFT_END * scale), SHAFT_WIDTH_PX,
                    axisColor(a));
      batch.addCone(pos + dir * (SHAFT_END * scale), dir,
                    (TOTAL_LENGTH - SHAFT_END) * scale, HEAD_RADIUS * scale,
                    axisColor(a));
    }
    batch.addSphere(pos, CENTER_RADIUS * scale, CENTER_COLOR);
    break;
  case GizmoMode::Rotate:
    for (int a = 0; a < 3; a++)
      batch.addCircle(pos, RING_TANGENT1[a], RING_TANGENT2[a],
                      (RING_INNER_RADIUS + RING_OUTER_RADIUS) * 0.5f * scale,
                      RING_WIDTH_PX, axisColor(a), 64);
    break;
  case GizmoMode::Scale:
    for (int a = 0; a < 3; a++) {
      const PhVector3f &dir = AXIS_DIRS[a];
      batch.addLine(pos + dir * (SHAFT_START * scale),
                    pos + dir * (SHAFT_END * scale), SHAFT_WIDTH_PX,
                    axisColor(a));
      // Cube handle covering the [SHAFT_END, TOTAL_LENGTH] span of the axis
      float center = (SHAFT_END + TOTAL_LENGTH) * 0.5f;
      float half = (TOTAL_LENGTH - SHAFT_END) * 0.5f;
      float extents[3] = {HEAD_RADIUS, HEAD_RADIUS, HEAD_RADIUS};
      extents[a] = half;
      batch.addBox(pos + dir * (center * scale),
                   PhVector3f(extents[0], extents[1], extents[2]) * scale,
                   axisColor(a));
    }
    {
      float r = CENTER_RADIUS * 1.5f * scale;
      batch.addWireBox(pos, {r, r, r}, WIRE_WIDTH_PX, CENTER_COLOR);
    }
    break;
  }

  batch.flush(cb, vp, viewportWidth, viewportHeight);
}

// ---------------------------------------------------------------------------
// Ray computation
// ---------------------------------------------------------------------------
std::pair<PhVector3f, PhVector3f>
PhGizmoComponent3d::computeRay(float screenX, float screenY) const {
  auto *node = getNode();
  if (!node)
    return {{}, {}};
  auto *cam = _impl->camera;
  if (!cam)
    return {{}, {}};

  float w = static_cast<float>(_impl->viewportWidth);
  float h = static_cast<float>(_impl->viewportHeight);
  if (w <= 0 || h <= 0)
    return {{}, {}};

  float ndcX = 2.0f * screenX / w - 1.0f;
  float ndcY = 1.0f - 2.0f * screenY / h;

  PhMatrix4f invVP = cam->getViewProjectionMatrix().inverse();
  auto unproject = [&](float z) -> PhVector3f {
    auto hv = invVP * PhVector4f(ndcX, ndcY, z, 1.0f);
    float iw = hv(3);
    return {hv(0) / iw, hv(1) / iw, hv(2) / iw};
  };

  PhVector3f near = unproject(0.0f);
  PhVector3f far = unproject(1.0f);
  return {near, (far - near).normalized()};
}

// ---------------------------------------------------------------------------
// Event handling
// ---------------------------------------------------------------------------
bool PhGizmoComponent3d::onEvent(const PhEvent &event) {
  // A locked node cannot be transformed via the gizmo.
  if (auto *node = getNode(); node && node->isLockedInHierarchy())
    return false;
  if (auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  return false;
}

bool PhGizmoComponent3d::onMouseButton(const PhMouseButtonEvent &e) {
  if (e.button != PhMouseButtonEvent::Button::Left)
    return false;

  auto *node = getNode();
  if (!node)
    return false;

  if (e.action == PhMouseButtonEvent::Action::Press) {
    auto [rayOrigin, rayDir] = computeRay(e.x, e.y);
    if (rayDir.norm() < 0.5f)
      return false;

    PhMatrix4f world = node->getWorldMatrix();
    PhVector3f gizmoPos(world(0, 3), world(1, 3), world(2, 3));
    float scale = (rayOrigin - gizmoPos).norm() * SCALE_FACTOR;

    // Hit test
    int hitAxis = -1;
    if (_impl->mode == GizmoMode::Rotate) {
      float bestT = 0.0f;
      for (int a = 0; a < 3; a++) {
        float denom = AXIS_DIRS[a].dot(rayDir);
        if (std::abs(denom) < 1e-6f)
          continue;
        float t = AXIS_DIRS[a].dot(gizmoPos - rayOrigin) / denom;
        if (t <= 0.0f)
          continue;
        PhVector3f P = rayOrigin + rayDir * t;
        float dist = (P - gizmoPos).norm() / scale;
        if (dist >= RING_INNER_RADIUS && dist <= RING_OUTER_RADIUS) {
          if (hitAxis < 0 || t < bestT) {
            hitAxis = a;
            bestT = t;
          }
        }
      }
    } else {
      float hitRadius = scale * HIT_RADIUS_LOCAL;
      float bestDist = hitRadius;
      for (int a = 0; a < 3; a++) {
        float t = closestAxisParam(rayOrigin, rayDir, gizmoPos, AXIS_DIRS[a]);
        if (t < scale * 0.05f || t > scale * TOTAL_LENGTH * 1.1f)
          continue;
        PhVector3f axPt = gizmoPos + AXIS_DIRS[a] * t;
        float s = (axPt - rayOrigin).dot(rayDir);
        if (s < 0.0f)
          continue;
        float dist = (axPt - (rayOrigin + rayDir * s)).norm();
        if (dist < bestDist) {
          bestDist = dist;
          hitAxis = a;
        }
      }
    }

    if (hitAxis < 0)
      return false;

    _impl->dragAxis = hitAxis;
    _impl->dragWorldStart = gizmoPos;

    if (_impl->mode == GizmoMode::Translate) {
      _impl->dragNodeStart = node->transform().position();
      _impl->dragParamStart =
          closestAxisParam(rayOrigin, rayDir, gizmoPos, AXIS_DIRS[hitAxis]);
    } else if (_impl->mode == GizmoMode::Rotate) {
      _impl->dragRotStart = node->transform().rotation();
      float denom = AXIS_DIRS[hitAxis].dot(rayDir);
      float t = std::abs(denom) > 1e-6f
                    ? AXIS_DIRS[hitAxis].dot(gizmoPos - rayOrigin) / denom
                    : 0.0f;
      PhVector3f P = rayOrigin + rayDir * t;
      PhVector3f local = P - gizmoPos;
      _impl->dragAngleLast = std::atan2(RING_TANGENT2[hitAxis].dot(local),
                                        RING_TANGENT1[hitAxis].dot(local));
      _impl->dragAngleAccum = 0.0f;
    } else { // Scale
      _impl->dragScaleStart = node->transform().scale();
      _impl->dragNodeStart = node->transform().position();
      _impl->dragParamStart =
          closestAxisParam(rayOrigin, rayDir, gizmoPos, AXIS_DIRS[hitAxis]);
      _impl->dragWorldScale = scale;
      if (_impl->dragWorldScale < 1e-4f)
        _impl->dragWorldScale = 1e-4f;
    }
    return true;
  }

  if (e.action == PhMouseButtonEvent::Action::Release && _impl->dragAxis >= 0) {
    auto *cs = PhEngine::getInstance().getSubsystem<PhCommandServer>();
    int axis = _impl->dragAxis;
    _impl->dragAxis = -1;

    // Record one command per drag, but only if the value actually changed
    // (a click without movement leaves the value untouched).
    auto commit = [&](const char *prop, PhVariant oldV, PhVariant newV) {
      if (cs && !PhReflectionArchive::valueEquals(oldV, newV))
        cs->execute(
            std::make_unique<PhSetPropertyCommand>(node, prop, oldV, newV));
    };

    if (_impl->mode == GizmoMode::Translate) {
      PhVector3f finalPos = node->transform().position();
      node->transform().setPosition(_impl->dragNodeStart);
      commit("position",
             PhVariant(std::make_shared<PhVector3f>(_impl->dragNodeStart)),
             PhVariant(std::make_shared<PhVector3f>(finalPos)));
    } else if (_impl->mode == GizmoMode::Rotate) {
      PhQuaternionf finalRot = node->transform().rotation();
      node->transform().setRotation(_impl->dragRotStart);
      commit("rotation",
             PhVariant(std::make_shared<PhQuaternionf>(_impl->dragRotStart)),
             PhVariant(std::make_shared<PhQuaternionf>(finalRot)));
    } else {
      PhVector3f finalScale = node->transform().scale();
      node->transform().setScale(_impl->dragScaleStart);
      commit("scale",
             PhVariant(std::make_shared<PhVector3f>(_impl->dragScaleStart)),
             PhVariant(std::make_shared<PhVector3f>(finalScale)));
    }
    (void)axis;
    return true;
  }
  return false;
}

bool PhGizmoComponent3d::onMouseMove(const PhMouseMoveEvent &e) {
  auto *node = getNode();
  if (!node)
    return false;

  if (_impl->dragAxis < 0) {
    // Hover: update highlight axis
    auto [rayOrigin, rayDir] = computeRay(e.x, e.y);
    if (rayDir.norm() < 0.5f) {
      _impl->highlightAxis = -1;
      return false;
    }

    PhMatrix4f world = node->getWorldMatrix();
    PhVector3f gizmoPos(world(0, 3), world(1, 3), world(2, 3));
    float scale = (rayOrigin - gizmoPos).norm() * SCALE_FACTOR;

    int hitAxis = -1;
    if (_impl->mode == GizmoMode::Rotate) {
      for (int a = 0; a < 3; a++) {
        float denom = AXIS_DIRS[a].dot(rayDir);
        if (std::abs(denom) < 1e-6f)
          continue;
        float t = AXIS_DIRS[a].dot(gizmoPos - rayOrigin) / denom;
        if (t <= 0.0f)
          continue;
        PhVector3f P = rayOrigin + rayDir * t;
        float dist = (P - gizmoPos).norm() / scale;
        if (dist >= RING_INNER_RADIUS && dist <= RING_OUTER_RADIUS) {
          hitAxis = a;
          break;
        }
      }
    } else {
      float hitRadius = scale * HIT_RADIUS_LOCAL;
      float bestDist = hitRadius;
      for (int a = 0; a < 3; a++) {
        float t = closestAxisParam(rayOrigin, rayDir, gizmoPos, AXIS_DIRS[a]);
        if (t < scale * 0.05f || t > scale * TOTAL_LENGTH * 1.1f)
          continue;
        PhVector3f axPt = gizmoPos + AXIS_DIRS[a] * t;
        float s = (axPt - rayOrigin).dot(rayDir);
        if (s < 0.0f)
          continue;
        float dist = (axPt - (rayOrigin + rayDir * s)).norm();
        if (dist < bestDist) {
          bestDist = dist;
          hitAxis = a;
        }
      }
    }
    _impl->highlightAxis = hitAxis;
    return false; // don't consume hover moves
  }

  // Active drag
  auto [rayOrigin, rayDir] = computeRay(e.x, e.y);
  if (rayDir.norm() < 0.5f)
    return true;

  int axis = _impl->dragAxis;
  if (_impl->mode == GizmoMode::Translate) {
    float t = closestAxisParam(rayOrigin, rayDir, _impl->dragWorldStart,
                               AXIS_DIRS[axis]);
    PhVector3f delta = AXIS_DIRS[axis] * (t - _impl->dragParamStart);
    node->transform().setPosition(_impl->dragNodeStart + delta);

  } else if (_impl->mode == GizmoMode::Rotate) {
    float denom = AXIS_DIRS[axis].dot(rayDir);
    if (std::abs(denom) > 1e-6f) {
      float t = AXIS_DIRS[axis].dot(_impl->dragWorldStart - rayOrigin) / denom;
      PhVector3f P = rayOrigin + rayDir * t;
      PhVector3f local = P - _impl->dragWorldStart;
      float angleNow = std::atan2(RING_TANGENT2[axis].dot(local),
                                  RING_TANGENT1[axis].dot(local));
      float delta = angleNow - _impl->dragAngleLast;
      if (delta > std::numbers::pi_v<float>)
        delta -= 2.0f * std::numbers::pi_v<float>;
      if (delta < -std::numbers::pi_v<float>)
        delta += 2.0f * std::numbers::pi_v<float>;
      _impl->dragAngleLast = angleNow;
      _impl->dragAngleAccum += delta;
      PhQuaternionf axRot(AXIS_DIRS[axis], _impl->dragAngleAccum);
      node->transform().setRotation((axRot * _impl->dragRotStart).normalized());
    }
  } else { // Scale
    float t = closestAxisParam(rayOrigin, rayDir, _impl->dragWorldStart,
                               AXIS_DIRS[axis]);
    float scaleDelta = (t - _impl->dragParamStart) / _impl->dragWorldScale;
    PhVector3f newScale = _impl->dragScaleStart;
    float *sc = &newScale.x();
    sc[axis] = std::max(0.001f, _impl->dragScaleStart[axis] + scaleDelta);
    node->transform().setScale(newScale);
  }
  return true;
}
