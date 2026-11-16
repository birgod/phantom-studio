#include "scene/3d/components/PhTransformGizmoComponent3d.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "core/PhRef.hpp"
#include "event/PhEvent.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "math/PhProjection3d.hpp"
#include "math/PhQuaternion.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/PhScene.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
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
namespace {

// What a drag has done so far, in world space about where the gizmo stood when
// it began: the change every other moving node goes through too.
struct GizmoChange {
  PhVector3f translation{0.0f, 0.0f, 0.0f};
  PhQuaternionf rotation;
  PhVector3f scale{1.0f, 1.0f, 1.0f}; // per world axis
};

} // namespace

struct PhTransformGizmoComponent3d::Impl {
  // A node the drag moves, as it was when the drag began. Held by id: the
  // drag spans many events, and the node may go between them.
  struct Target {
    std::string id;
    PhVector3f position;
    PhQuaternionf rotation;
    PhVector3f scale;
    PhVector3f worldPosition;
    PhQuaternionf worldRotation;
  };

  // The gizmo's own node and the rest of the selection, once each.
  std::vector<PhNode3d *> selected(PhNode3d &leader) const;
  // Where the gizmo stands: the median of the selected nodes' origins.
  PhVector3f pivot(PhNode3d &leader) const;
  void gatherTargets(PhNode3d &leader);
  void moveTargets(PhNode3d &leader, const GizmoChange &change);
  void commitTargets(PhNode3d &leader, PhCommandServer *cs);
  PhNode3d *resolve(const PhNode3d &leader, const std::string &id) const;

  std::vector<std::string> selection;
  std::vector<Target> targets;

  PhTransformGizmoMode mode = PhTransformGizmoMode::Translate;
  int highlightAxis = -1;
  // The view it is drawn for. Watched: the editor camera can go with its
  // scene while the gizmo is still told about it.
  PhRef<PhCameraComponent3d> camera;
  uint32_t viewportWidth = 1;
  uint32_t viewportHeight = 1;

  PhPrimitiveBatch batch;

  // drag state
  int dragAxis = -1;
  PhVector3f dragWorldStart;
  float dragParamStart = 0.0f;
  float dragAngleLast = 0.0f;
  float dragAngleAccum = 0.0f;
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

PhNode3d *
PhTransformGizmoComponent3d::Impl::resolve(const PhNode3d &leader,
                                           const std::string &id) const {
  auto *scene = leader.getScene();
  return scene ? dynamic_cast<PhNode3d *>(scene->findObjectById(id)) : nullptr;
}

std::vector<PhNode3d *>
PhTransformGizmoComponent3d::Impl::selected(PhNode3d &leader) const {
  std::vector<PhNode3d *> nodes{&leader};
  for (const auto &id : selection)
    if (auto *node = resolve(leader, id);
        node && std::ranges::find(nodes, node) == nodes.end())
      nodes.push_back(node);
  return nodes;
}

PhVector3f PhTransformGizmoComponent3d::Impl::pivot(PhNode3d &leader) const {
  const auto nodes = selected(leader);
  PhVector3f sum(0.0f, 0.0f, 0.0f);
  for (const auto *node : nodes)
    sum = sum + PhTransformf(node->getWorldMatrix()).position();
  return sum / static_cast<float>(nodes.size());
}

void PhTransformGizmoComponent3d::Impl::gatherTargets(PhNode3d &leader) {
  targets.clear();
  const auto nodes = selected(leader);
  auto isAncestor = [](const PhNode3d *ancestor, const PhNode3d *node) {
    for (auto *p = node->getParent(); p; p = p->getParent())
      if (p == ancestor)
        return true;
    return false;
  };
  for (auto *node : nodes) {
    // A node under another that moves is carried by it.
    if (node->isTransformLockedInHierarchy() ||
        std::ranges::any_of(nodes, [&](const PhNode3d *other) {
          return isAncestor(other, node);
        }))
      continue;
    const PhTransformf world(node->getWorldMatrix());
    targets.push_back({node->getId(), node->transform().position(),
                       node->transform().rotation(), node->transform().scale(),
                       world.position(), world.rotation()});
  }
}

void PhTransformGizmoComponent3d::Impl::moveTargets(PhNode3d &leader,
                                                    const GizmoChange &change) {
  const PhVector3f pivot = dragWorldStart;
  for (const auto &target : targets) {
    auto *node = resolve(leader, target.id);
    if (!node)
      continue;
    const PhMatrix4f parentWorld = node->getParent()
                                       ? node->getParent()->getWorldMatrix()
                                       : PhMatrix4f::Identity();
    auto toParent = [&](const PhVector3f &world) {
      const auto local = parentWorld.inverse() *
                         PhVector4f(world.x(), world.y(), world.z(), 1);
      return PhVector3f(local(0), local(1), local(2));
    };

    if (mode == PhTransformGizmoMode::Translate) {
      node->transform().setPosition(
          target.position + node->worldDirectionToParent(change.translation));
    } else if (mode == PhTransformGizmoMode::Rotate) {
      node->transform().setPosition(
          toParent(pivot + change.rotation * (target.worldPosition - pivot)));
      const PhQuaternionf parentRotation = PhTransformf(parentWorld).rotation();
      node->transform().setRotation(
          (parentRotation.inverse() * change.rotation * parentRotation *
           target.rotation)
              .normalized());
    } else {
      const PhVector3f offset = target.worldPosition - pivot;
      node->transform().setPosition(
          toParent(pivot + PhVector3f(offset.x() * change.scale.x(),
                                      offset.y() * change.scale.y(),
                                      offset.z() * change.scale.z())));
      // Each world axis stretches the local axes by how much they lie along
      // it. This follows the world axis for a rotated object (Blender-like)
      // without shear; an unrotated one scales exactly the axes dragged.
      PhVector3f scale = target.scale;
      for (int i = 0; i < 3; ++i) {
        float stretch = 1.0f;
        for (int a = 0; a < 3; ++a) {
          const PhVector3f n = target.worldRotation.inverse() * AXIS_DIRS[a];
          stretch += (change.scale[a] - 1.0f) * n[i] * n[i];
        }
        scale[i] = std::max(0.001f, target.scale[i] * stretch);
      }
      node->transform().setScale(scale);
    }
  }
}

void PhTransformGizmoComponent3d::Impl::commitTargets(PhNode3d &leader,
                                                      PhCommandServer *cs) {
  auto commit = [&](PhNode3d *node, const char *prop, PhVariant oldV,
                    PhVariant newV) {
    if (cs && !PhReflectionArchive::valueEquals(oldV, newV))
      cs->execute(
          std::make_unique<PhSetPropertyCommand>(node, prop, oldV, newV));
  };
  auto vec3 = [](const PhVector3f &v) {
    return PhVariant(std::make_shared<PhVector3f>(v));
  };
  for (const auto &target : targets) {
    auto *node = resolve(leader, target.id);
    if (!node)
      continue;
    // Put it back where it was, so the commands are what move it.
    const PhVector3f position = node->transform().position();
    const PhQuaternionf rotation = node->transform().rotation();
    const PhVector3f scale = node->transform().scale();
    node->transform().setPosition(target.position);
    node->transform().setRotation(target.rotation);
    node->transform().setScale(target.scale);
    commit(node, "position", vec3(target.position), vec3(position));
    commit(node, "rotation",
           PhVariant(std::make_shared<PhQuaternionf>(target.rotation)),
           PhVariant(std::make_shared<PhQuaternionf>(rotation)));
    commit(node, "scale", vec3(target.scale), vec3(scale));
  }
  targets.clear();
}

// ---------------------------------------------------------------------------
// PhTransformGizmoComponent3d
// ---------------------------------------------------------------------------
PhTransformGizmoComponent3d::PhTransformGizmoComponent3d()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhTransformGizmoComponent3d::~PhTransformGizmoComponent3d() = default;

void PhTransformGizmoComponent3d::setSelection(
    std::vector<std::string> objectIds) {
  _impl->selection = std::move(objectIds);
}

PhVector3f PhTransformGizmoComponent3d::getPivot() const {
  auto *node = getNode();
  return node ? _impl->pivot(*node) : PhVector3f(0.0f, 0.0f, 0.0f);
}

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
  _impl->camera = PhRef<PhCameraComponent3d>(camera);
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

  const PhVector3f pos = _impl->pivot(*node);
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
  if (auto *camera = _impl->camera.get(); camera && camera->getNode()) {
    camR = camera->getNode()->transform().right();
    camU = camera->getNode()->transform().up();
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
  auto *cam = _impl->camera.get();
  if (!cam)
    return {{}, {}};

  float w = static_cast<float>(_impl->viewportWidth);
  float h = static_cast<float>(_impl->viewportHeight);
  if (w <= 0 || h <= 0)
    return {{}, {}};

  float ndcX = 2.0f * screenX / w - 1.0f;
  float ndcY = 1.0f - 2.0f * screenY / h;

  // The pivot stays where the drag began while one is going: the ray must not
  // move under the cursor as the selection does.
  const PhVector3f gizmoPos =
      _impl->dragAxis >= 0 ? _impl->dragWorldStart : _impl->pivot(*node);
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
  auto *cam = _impl->camera.get();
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
  const float halfW = halfH * cam->getAspectRatio() / cam->getPixelAspect();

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
  // A locked node, or one whose transform is locked, is not moved here.
  if (auto *node = getNode(); node && node->isTransformLockedInHierarchy())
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

    const PhVector3f gizmoPos = _impl->pivot(*node);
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
    _impl->gatherTargets(*node);

    if (hitAxis >= 3) { // Plane handle
      _impl->dragPlaneStart = planeHit;
      if (_impl->mode == PhTransformGizmoMode::Scale) {
        _impl->dragPlaneDistStart = (planeHit - gizmoPos).norm();
        if (_impl->dragPlaneDistStart < 1e-4f)
          _impl->dragPlaneDistStart = 1e-4f;
      }
    } else if (_impl->mode == PhTransformGizmoMode::Translate) {
      _impl->dragParamStart =
          closestAxisParam(rayOrigin, rayDir, gizmoPos, AXIS_DIRS[hitAxis]);
    } else if (_impl->mode == PhTransformGizmoMode::Rotate) {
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
    _impl->dragAxis = -1;
    // One command per node and property that actually changed (a click
    // without movement leaves them untouched), the whole selection one step.
    auto *cs = PhEngine::getInstance().findSubsystem<PhCommandServer>();
    PhCommandGroupScope group(
        cs, _impl->targets.size(),
        _impl->mode == PhTransformGizmoMode::Translate ? "Move"
        : _impl->mode == PhTransformGizmoMode::Rotate  ? "Rotate"
                                                       : "Scale");
    _impl->commitTargets(*node, cs);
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

    const PhVector3f gizmoPos = _impl->pivot(*node);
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

  // Active drag
  auto [rayOrigin, rayDir] = computeRay(e.x, e.y);
  if (rayDir.norm() < 0.5f)
    return true;

  int axis = _impl->dragAxis;
  GizmoChange change;
  if (axis >= 3) { // Plane handle (translate or scale on two axes)
    const int perp = axis - 3;
    const PhVector3f &n = AXIS_DIRS[perp];
    float denom = n.dot(rayDir);
    if (std::abs(denom) > 1e-6f) {
      float t = n.dot(_impl->dragWorldStart - rayOrigin) / denom;
      PhVector3f hit = rayOrigin + rayDir * t;
      if (_impl->mode == PhTransformGizmoMode::Translate) {
        change.translation = hit - _impl->dragPlaneStart; // lies in the plane
      } else { // Scale the two in-plane axes together
        float factor =
            (hit - _impl->dragWorldStart).norm() / _impl->dragPlaneDistStart;
        change.scale[PLANE_AXES[perp][0]] = factor;
        change.scale[PLANE_AXES[perp][1]] = factor;
      }
    }
  } else if (_impl->mode == PhTransformGizmoMode::Translate) {
    float t = closestAxisParam(rayOrigin, rayDir, _impl->dragWorldStart,
                               AXIS_DIRS[axis]);
    change.translation = AXIS_DIRS[axis] * (t - _impl->dragParamStart);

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
      change.rotation = PhQuaternionf(AXIS_DIRS[axis], _impl->dragAngleAccum);
    }
  } else { // Scale (single axis)
    float dx = e.x - _impl->dragMouseStartX;
    float dy = e.y - _impl->dragMouseStartY;
    float along =
        dx * _impl->dragAxisScreen.x() + dy * _impl->dragAxisScreen.y();
    change.scale[axis] = std::max(0.001f, 1.0f + along / SCALE_PIXELS);
  }
  _impl->moveTargets(*node, change);
  return true;
}
