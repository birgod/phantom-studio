#include "PhTransformGizmoComponent3d.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhCommandServer.hpp"
#include "PhEngine.hpp"
#include "PhEvent.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include "PhNode3d.hpp"
#include "PhProjection3d.hpp"
#include "PhQuaternion.hpp"
#include "PhReflectionArchive.hpp"
#include "PhSetPropertyCommand.hpp"
#include <cmath>
#include <limits>
#include <numbers>

// ---------------------------------------------------------------------------
// Constants (same proportions as the original PhGizmoRenderer)
// ---------------------------------------------------------------------------
static constexpr float SHAFT_START = 0.10f;
static constexpr float SHAFT_END = 0.75f;
static constexpr float CONE_RADIUS = 0.05f; // translate arrow head (sharp)
static constexpr float TOTAL_LENGTH = 1.00f;
static constexpr float CENTER_RADIUS = 0.10f; // center circle
static constexpr float RING_INNER_RADIUS = 0.80f;
static constexpr float RING_OUTER_RADIUS = 0.90f;
static constexpr float OUTER_CIRCLE_RADIUS = 1.0f; // rotate/scale boundary ring
static constexpr float SCALE_BOX_CENTER = 0.9f; // scale cube position on axis
static constexpr float SCALE_BOX_HALF = 0.05f;  // scale cube half-size (cube)
static constexpr float HIT_RADIUS_LOCAL = 0.18f;
// On-screen length of the gizmo (the full axis span) in pixels. The gizmo is
// rendered at a constant pixel size regardless of zoom/projection.
static constexpr float GIZMO_PIXELS = 90.0f;
// Mouse travel (pixels) along an axis that doubles the scale on that axis.
static constexpr float SCALE_PIXELS = 200.0f;

static constexpr float SHAFT_WIDTH_PX = 3.0f;
static constexpr float OUTER_WIDTH_PX = 5.0f; // rotate/scale boundary circle
static constexpr float RING_WIDTH_PX =
    OUTER_WIDTH_PX; // rotate axis bars (match outer)
static constexpr float WIRE_WIDTH_PX = 2.0f;

// Plane handles (translate/scale on two axes at once): a small square offset
// from the origin into each axis pair's quadrant.
static constexpr float PLANE_OFFSET =
    0.32f; // square center along each in-plane axis
static constexpr float PLANE_HALF = 0.07f; // square half-size

static const PhVector3f AXIS_DIRS[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};

// For a plane whose normal is axis p, the two in-plane axis indices.
// p=0 (X) -> YZ, p=1 (Y) -> XZ, p=2 (Z) -> XY.
static const int PLANE_AXES[3][2] = {{1, 2}, {0, 2}, {0, 1}};

// Match the navigation gizmo palette (NavigationGizmo.qml).
static const PhColor AXIS_COLORS[3] = {
    {0.878f, 0.314f, 0.314f, 1.0f}, // X #E05050
    {0.376f, 0.753f, 0.314f, 1.0f}, // Y #60C050
    {0.314f, 0.502f, 0.878f, 1.0f}, // Z #5080E0
};
static const PhColor CENTER_COLOR{0.9f, 0.9f, 0.9f, 1.0f};
// Opaque: a semi-transparent stroke double-blends where the polyline segments
// overlap at each joint, showing as darker seams.
static const PhColor OUTER_COLOR{0.72f, 0.72f, 0.72f, 1.0f};

// Hover highlight: the axis colour brightened toward white (Blender-style).
static PhColor highlighted(const PhColor &c) {
  return c.lerp(PhColor(1.0f, 1.0f, 1.0f, 1.0f), 0.5f);
}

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

// Returns the perpendicular axis (0..2) of the plane handle hit by the ray, or
// -1. On hit, outHit is the ray/plane intersection point.
static int hitTestPlane(const PhVector3f &rayOrigin, const PhVector3f &rayDir,
                        const PhVector3f &gizmoPos, float scale,
                        PhVector3f &outHit) {
  int best = -1;
  float bestT = std::numeric_limits<float>::max();
  for (int p = 0; p < 3; p++) {
    const PhVector3f &n = AXIS_DIRS[p];
    float denom = n.dot(rayDir);
    if (std::abs(denom) < 1e-6f)
      continue;
    float t = n.dot(gizmoPos - rayOrigin) / denom;
    if (t <= 0.0f)
      continue;
    PhVector3f hit = rayOrigin + rayDir * t;
    PhVector3f d = hit - gizmoPos;
    float du = AXIS_DIRS[PLANE_AXES[p][0]].dot(d) / scale;
    float dv = AXIS_DIRS[PLANE_AXES[p][1]].dot(d) / scale;
    if (std::abs(du - PLANE_OFFSET) <= PLANE_HALF &&
        std::abs(dv - PLANE_OFFSET) <= PLANE_HALF && t < bestT) {
      bestT = t;
      best = p;
      outHit = hit;
    }
  }
  return best;
}

// ---------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------
struct PhTransformGizmoComponent3d::Impl {
  PhTransformGizmoMode mode = PhTransformGizmoMode::Translate;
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
  // Single-axis scale: the axis' screen-space direction and the press mouse
  // position, so scale is driven by mouse travel projected onto that direction.
  PhVector2f dragAxisScreen;
  float dragMouseStartX = 0.0f;
  float dragMouseStartY = 0.0f;
  // Plane-handle drag: the ray/plane hit at press, and its distance from the
  // gizmo origin (used as the scale reference).
  PhVector3f dragPlaneStart;
  float dragPlaneDistStart = 1.0f;
};

// ---------------------------------------------------------------------------
// PhTransformGizmoComponent3d
// ---------------------------------------------------------------------------
PhTransformGizmoComponent3d::PhTransformGizmoComponent3d()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhTransformGizmoComponent3d::~PhTransformGizmoComponent3d() = default;

void PhTransformGizmoComponent3d::setMode(PhTransformGizmoMode mode) {
  _impl->mode = mode;
  _impl->dragAxis = -1;
}
PhTransformGizmoMode PhTransformGizmoComponent3d::getMode() const {
  return _impl->mode;
}
bool PhTransformGizmoComponent3d::isDragging() const {
  return _impl->dragAxis >= 0;
}

void PhTransformGizmoComponent3d::setView(PhCameraComponent3d *camera,
                                          uint32_t viewportWidth,
                                          uint32_t viewportHeight) {
  _impl->camera = camera;
  _impl->viewportWidth = viewportWidth;
  _impl->viewportHeight = viewportHeight;
}

PhCursorShape PhTransformGizmoComponent3d::desiredCursor() const {
  int axis = _impl->dragAxis >= 0 ? _impl->dragAxis : _impl->highlightAxis;
  if (axis < 0)
    return PhCursorShape::Default;
  switch (_impl->mode) {
  case PhTransformGizmoMode::Rotate:
    return PhCursorShape::Rotate;
  case PhTransformGizmoMode::Scale:
    return PhCursorShape::ResizeH;
  case PhTransformGizmoMode::Translate:
  default:
    return PhCursorShape::Move;
  }
}

void PhTransformGizmoComponent3d::onStart() {}

void PhTransformGizmoComponent3d::onStop() { invalidateGpu(); }

void PhTransformGizmoComponent3d::invalidateGpu() { _impl->batch.invalidate(); }

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
void PhTransformGizmoComponent3d::render(PhGpuCommandBuffer &cb,
                                         const PhMatrix4f &vp,
                                         const PhVector3f &cameraPos,
                                         float viewportWidth,
                                         float viewportHeight) {
  auto *node = getNode();
  if (!node)
    return;
  if (viewportWidth <= 0 || viewportHeight <= 0)
    return;

  (void)vp;
  (void)cameraPos;

  PhMatrix4f world = node->getWorldMatrix();
  PhVector3f pos(world(0, 3), world(1, 3), world(2, 3));
  PhMatrix4f gizmoVP;
  float scale;
  gizmoView(pos, gizmoVP, scale);

  const int hi = _impl->highlightAxis;
  auto axisColor = [&](int a) {
    return a == hi ? highlighted(AXIS_COLORS[a]) : AXIS_COLORS[a];
  };

  auto &batch = _impl->batch;
  batch.setSampleCount(PhGpuSampleCount::Count1);
  batch.clear();

  // Plane handles (shared by translate and scale): a filled, semi-transparent
  // square with a solid border, tinted by the plane's normal axis.
  auto drawPlanes = [&]() {
    for (int p = 0; p < 3; p++) {
      const bool hl = hi == 3 + p;
      const PhVector3f &U = AXIS_DIRS[PLANE_AXES[p][0]];
      const PhVector3f &V = AXIS_DIRS[PLANE_AXES[p][1]];
      const float lo = (PLANE_OFFSET - PLANE_HALF) * scale;
      const float hi2 = (PLANE_OFFSET + PLANE_HALF) * scale;
      PhVector3f c[4] = {pos + U * lo + V * lo, pos + U * hi2 + V * lo,
                         pos + U * hi2 + V * hi2, pos + U * lo + V * hi2};
      const uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
      PhColor fill = hl ? highlighted(AXIS_COLORS[p]) : AXIS_COLORS[p];
      batch.addTriangles(c, 4, idx, 6, fill.withAlpha(hl ? 0.5f : 0.28f));
      PhColor border = hl ? highlighted(AXIS_COLORS[p]) : AXIS_COLORS[p];
      for (int i = 0; i < 4; i++)
        batch.addLine(c[i], c[(i + 1) % 4], WIRE_WIDTH_PX, border);
    }
  };

  // Camera-facing circle for the center marker and the rotate/scale boundary.
  PhVector3f camR(1, 0, 0), camU(0, 1, 0);
  if (_impl->camera && _impl->camera->getNode()) {
    camR = _impl->camera->getNode()->transform().right();
    camU = _impl->camera->getNode()->transform().up();
  }
  auto drawFacingCircle = [&](float radius, float widthPx, const PhColor &col) {
    batch.addCircle(pos, camR, camU, radius * scale, widthPx, col, 48);
  };

  switch (_impl->mode) {
  case PhTransformGizmoMode::Translate:
    for (int a = 0; a < 3; a++) {
      const PhVector3f &dir = AXIS_DIRS[a];
      batch.addLine(pos + dir * (SHAFT_START * scale),
                    pos + dir * (SHAFT_END * scale), SHAFT_WIDTH_PX,
                    axisColor(a));
      batch.addCone(pos + dir * (SHAFT_END * scale), dir,
                    (TOTAL_LENGTH - SHAFT_END) * scale, CONE_RADIUS * scale,
                    axisColor(a));
    }
    drawPlanes();
    break;
  case PhTransformGizmoMode::Rotate:
    for (int a = 0; a < 3; a++)
      batch.addCircle(pos, RING_TANGENT1[a], RING_TANGENT2[a],
                      (RING_INNER_RADIUS + RING_OUTER_RADIUS) * 0.5f * scale,
                      RING_WIDTH_PX, axisColor(a), 64);
    drawFacingCircle(OUTER_CIRCLE_RADIUS, OUTER_WIDTH_PX, OUTER_COLOR);
    break;
  case PhTransformGizmoMode::Scale:
    for (int a = 0; a < 3; a++) {
      const PhVector3f &dir = AXIS_DIRS[a];
      batch.addLine(pos + dir * (SHAFT_START * scale),
                    pos + dir * ((SCALE_BOX_CENTER - SCALE_BOX_HALF) * scale),
                    SHAFT_WIDTH_PX, axisColor(a));
      // Small cube handle at the axis end.
      batch.addBox(pos + dir * (SCALE_BOX_CENTER * scale),
                   PhVector3f(SCALE_BOX_HALF, SCALE_BOX_HALF, SCALE_BOX_HALF) *
                       scale,
                   axisColor(a));
    }
    drawPlanes();
    drawFacingCircle(OUTER_CIRCLE_RADIUS, OUTER_WIDTH_PX, OUTER_COLOR);
    break;
  }

  // Unified center marker for all modes.
  drawFacingCircle(CENTER_RADIUS, WIRE_WIDTH_PX, CENTER_COLOR);

  batch.flush(cb, gizmoVP, viewportWidth, viewportHeight);
}

// ---------------------------------------------------------------------------
// Ray computation
// ---------------------------------------------------------------------------
std::pair<PhVector3f, PhVector3f>
PhTransformGizmoComponent3d::computeRay(float screenX, float screenY) const {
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

  PhMatrix4f world = node->getWorldMatrix();
  PhVector3f gizmoPos(world(0, 3), world(1, 3), world(2, 3));
  PhMatrix4f gizmoVP;
  float scale;
  gizmoView(gizmoPos, gizmoVP, scale);
  PhMatrix4f invVP = gizmoVP.inverse();
  auto unproject = [&](float z) -> PhVector3f {
    auto hv = invVP * PhVector4f(ndcX, ndcY, z, 1.0f);
    float iw = hv(3);
    return {hv(0) / iw, hv(1) / iw, hv(2) / iw};
  };

  PhVector3f near = unproject(0.0f);
  PhVector3f far = unproject(1.0f);
  return {near, (far - near).normalized()};
}

void PhTransformGizmoComponent3d::gizmoView(const PhVector3f &gizmoPos,
                                            PhMatrix4f &outVP,
                                            float &outScale) const {
  auto *cam = _impl->camera;
  const float vpH = static_cast<float>(_impl->viewportHeight);
  if (!cam || vpH <= 0.0f) {
    outVP = PhMatrix4f::Identity();
    outScale = 1.0f;
    return;
  }

  const PhMatrix4f view = cam->getViewMatrix();
  const PhMatrix4f proj = cam->getProjectionMatrix();
  float p11 = std::abs(proj(1, 1)); // frustum Y scale (1/tan(fov/2) or 1/top)
  if (p11 < 1e-6f)
    p11 = 1e-6f;

  // Camera-space depth of the gizmo (ignored for orthographic).
  const auto cs =
      view * PhVector4f(gizmoPos.x(), gizmoPos.y(), gizmoPos.z(), 1.0f);
  const float camDepth = std::abs(cs(2));
  const bool ortho = cam->getProjectionType() ==
                     PhCameraComponent3d::ProjectionType::Orthographic;

  // Frustum half-height at the gizmo. This ortho projection matches the
  // perspective frustum exactly at the gizmo's depth, so the gizmo keeps its
  // screen position and size but loses perspective foreshortening.
  const float halfH = (ortho ? 1.0f : camDepth) / p11;
  const float halfW = halfH * cam->getAspectRatio();

  // World size mapping the gizmo span to GIZMO_PIXELS pixels.
  outScale = GIZMO_PIXELS * 2.0f * halfH / vpH;

  PhProjection3d gp;
  gp.setOrthographic(-halfW, halfW, -halfH, halfH, cam->getNearPlane(),
                     cam->getFarPlane());
  outVP = gp.getMatrix() * view;
}

// ---------------------------------------------------------------------------
// Event handling
// ---------------------------------------------------------------------------
bool PhTransformGizmoComponent3d::onEvent(const PhEvent &event) {
  // A locked node cannot be transformed via the gizmo.
  if (auto *node = getNode(); node && node->isLockedInHierarchy())
    return false;
  if (auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  return false;
}

bool PhTransformGizmoComponent3d::onMouseButton(const PhMouseButtonEvent &e) {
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
    PhMatrix4f gizmoVP;
    float scale;
    gizmoView(gizmoPos, gizmoVP, scale);
    (void)gizmoVP;

    // Hit test
    int hitAxis = -1;
    if (_impl->mode == PhTransformGizmoMode::Rotate) {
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

    // Plane handles (translate/scale only): checked when no axis was hit.
    PhVector3f planeHit;
    if (hitAxis < 0 && _impl->mode != PhTransformGizmoMode::Rotate) {
      int p = hitTestPlane(rayOrigin, rayDir, gizmoPos, scale, planeHit);
      if (p >= 0)
        hitAxis = 3 + p;
    }

    if (hitAxis < 0)
      return false;

    _impl->dragAxis = hitAxis;
    _impl->dragWorldStart = gizmoPos;

    if (hitAxis >= 3) { // Plane handle
      _impl->dragPlaneStart = planeHit;
      if (_impl->mode == PhTransformGizmoMode::Translate) {
        _impl->dragNodeStart = node->transform().position();
      } else { // Scale
        _impl->dragScaleStart = node->transform().scale();
        _impl->dragPlaneDistStart = (planeHit - gizmoPos).norm();
        if (_impl->dragPlaneDistStart < 1e-4f)
          _impl->dragPlaneDistStart = 1e-4f;
      }
    } else if (_impl->mode == PhTransformGizmoMode::Translate) {
      _impl->dragNodeStart = node->transform().position();
      _impl->dragParamStart =
          closestAxisParam(rayOrigin, rayDir, gizmoPos, AXIS_DIRS[hitAxis]);
    } else if (_impl->mode == PhTransformGizmoMode::Rotate) {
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
    } else { // Scale (single axis)
      _impl->dragScaleStart = node->transform().scale();
      _impl->dragRotStart = node->transform().rotation();
      _impl->dragMouseStartX = e.x;
      _impl->dragMouseStartY = e.y;
      // Screen-space direction of the axis: mouse travel projected onto it
      // drives the scale, giving a stable amount at any view angle (the
      // closest-point-on-axis method blows up when the axis faces the camera).
      const float vpW = static_cast<float>(_impl->viewportWidth);
      const float vpH = static_cast<float>(_impl->viewportHeight);
      auto toScreen = [&](const PhVector3f &p) -> PhVector2f {
        auto c = gizmoVP * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
        float iw = std::abs(c(3)) > 1e-6f ? c(3) : 1e-6f;
        return PhVector2f((c(0) / iw * 0.5f + 0.5f) * vpW,
                          (1.0f - (c(1) / iw * 0.5f + 0.5f)) * vpH);
      };
      PhVector2f dir =
          toScreen(gizmoPos + AXIS_DIRS[hitAxis]) - toScreen(gizmoPos);
      float len = dir.norm();
      _impl->dragAxisScreen =
          len > 1e-4f ? dir * (1.0f / len) : PhVector2f(1.0f, 0.0f);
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

    if (_impl->mode == PhTransformGizmoMode::Translate) {
      PhVector3f finalPos = node->transform().position();
      node->transform().setPosition(_impl->dragNodeStart);
      commit("position",
             PhVariant(std::make_shared<PhVector3f>(_impl->dragNodeStart)),
             PhVariant(std::make_shared<PhVector3f>(finalPos)));
    } else if (_impl->mode == PhTransformGizmoMode::Rotate) {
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

bool PhTransformGizmoComponent3d::onMouseMove(const PhMouseMoveEvent &e) {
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
    PhMatrix4f gizmoVP;
    float scale;
    gizmoView(gizmoPos, gizmoVP, scale);
    (void)gizmoVP;

    int hitAxis = -1;
    if (_impl->mode == PhTransformGizmoMode::Rotate) {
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
    if (hitAxis < 0 && _impl->mode != PhTransformGizmoMode::Rotate) {
      PhVector3f planeHit;
      int p = hitTestPlane(rayOrigin, rayDir, gizmoPos, scale, planeHit);
      if (p >= 0)
        hitAxis = 3 + p;
    }
    _impl->highlightAxis = hitAxis;
    return false; // don't consume hover moves
  }

  // Handles act on global axes, but a node's transform is stated relative to
  // its parent, so anything computed in world space has to come back through
  // the parent before it is written. Without this a rotated parent -- an
  // imported model's basis change, say -- sends the object off along the wrong
  // axis.
  const PhQuaternionf toParent =
      node->getParent() ? PhTransformf(node->getParent()->getWorldMatrix())
                              .rotation()
                              .inverse()
                        : PhQuaternionf();
  auto worldDirToParent = [&](const PhVector3f &world) {
    return node->worldDirectionToParent(world);
  };

  // Active drag
  auto [rayOrigin, rayDir] = computeRay(e.x, e.y);
  if (rayDir.norm() < 0.5f)
    return true;

  int axis = _impl->dragAxis;
  if (axis >= 3) { // Plane handle (translate or scale on two axes)
    const int perp = axis - 3;
    const PhVector3f &n = AXIS_DIRS[perp];
    float denom = n.dot(rayDir);
    if (std::abs(denom) > 1e-6f) {
      float t = n.dot(_impl->dragWorldStart - rayOrigin) / denom;
      PhVector3f hit = rayOrigin + rayDir * t;
      if (_impl->mode == PhTransformGizmoMode::Translate) {
        PhVector3f delta = hit - _impl->dragPlaneStart; // lies in the plane
        node->transform().setPosition(_impl->dragNodeStart +
                                      worldDirToParent(delta));
      } else { // Scale the two in-plane axes together
        float factor =
            (hit - _impl->dragWorldStart).norm() / _impl->dragPlaneDistStart;
        PhVector3f s = _impl->dragScaleStart;
        float comp[3] = {s.x(), s.y(), s.z()};
        comp[PLANE_AXES[perp][0]] *= factor;
        comp[PLANE_AXES[perp][1]] *= factor;
        node->transform().setScale(PhVector3f(comp[0], comp[1], comp[2]));
      }
    }
  } else if (_impl->mode == PhTransformGizmoMode::Translate) {
    float t = closestAxisParam(rayOrigin, rayDir, _impl->dragWorldStart,
                               AXIS_DIRS[axis]);
    PhVector3f delta = AXIS_DIRS[axis] * (t - _impl->dragParamStart);
    node->transform().setPosition(_impl->dragNodeStart +
                                  worldDirToParent(delta));

  } else if (_impl->mode == PhTransformGizmoMode::Rotate) {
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
      PhQuaternionf axRot((toParent * AXIS_DIRS[axis]).normalized(),
                          _impl->dragAngleAccum);
      node->transform().setRotation((axRot * _impl->dragRotStart).normalized());
    }
  } else { // Scale (single axis)
    float dx = e.x - _impl->dragMouseStartX;
    float dy = e.y - _impl->dragMouseStartY;
    float along =
        dx * _impl->dragAxisScreen.x() + dy * _impl->dragAxisScreen.y();
    float factor = std::max(0.001f, 1.0f + along / SCALE_PIXELS);

    // Distribute the global-axis scale onto the object's local scale factors by
    // how much each local axis aligns with the global axis. This follows the
    // world axis for a rotated object (Blender-like) without introducing shear;
    // for an unrotated object it scales exactly the one axis.
    PhVector3f nLocal =
        _impl->dragRotStart.inverse() * (toParent * AXIS_DIRS[axis]);
    float w[3] = {nLocal.x() * nLocal.x(), nLocal.y() * nLocal.y(),
                  nLocal.z() * nLocal.z()};
    PhVector3f newScale = _impl->dragScaleStart;
    float *sc = &newScale.x();
    for (int i = 0; i < 3; i++)
      sc[i] = std::max(0.001f, _impl->dragScaleStart[i] *
                                   (1.0f + (factor - 1.0f) * w[i]));
    node->transform().setScale(newScale);
  }
  return true;
}
