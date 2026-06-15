#include "PhEditorOverlayRenderer.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include "PhLightComponent3d.hpp"
#include "PhNode3d.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

static constexpr float SCALE_FACTOR = 0.10f;
static constexpr float CAMERA_DISPLAY_DEPTH = 1.0f;
static constexpr float CAMERA_MARKER_HALF_WIDTH = 0.25f;
static constexpr float CAMERA_MARKER_BASE_OFFSET = 0.025f;
static constexpr float CAMERA_MARKER_HEIGHT = 0.3f;
static constexpr float LINE_WIDTH_PX = 2.0f;

static const PhColor CAM_COLOR{1.0f, 1.0f, 1.0f, 1.0f};
static const PhColor LIGHT_COLOR{1.0f, 0.85f, 0.2f, 1.0f};
static const PhColor SPOT_COLOR{1.0f, 0.55f, 0.1f, 1.0f};

static PhVector3f xformPt(const PhMatrix4f &m, const PhVector3f &p) {
  PhVector4f h(p.x(), p.y(), p.z(), 1.0f);
  PhVector4f r(m.toEigen() * h.toEigen());
  return {r.x(), r.y(), r.z()};
}
static PhVector3f worldPos(const PhMatrix4f &m) {
  return {m(0, 3), m(1, 3), m(2, 3)};
}
static PhVector3f worldAxis(const PhMatrix4f &m, int col) {
  return PhVector3f(m(0, col), m(1, col), m(2, col)).normalized();
}

// ---------- component overlay builders ----------

static void buildCameraOverlay(PhCameraComponent3d *cam,
                               PhGpuPrimitiveBatch &batch) {
  if (!cam->getNode())
    return;
  const PhMatrix4f &world = cam->getNode()->getWorldMatrix();

  float fovRad = cam->getFieldOfView() * (std::numbers::pi_v<float> / 180.0f);
  float tanH = std::tan(fovRad * 0.5f);
  float ar = cam->getAspectRatio();
  float hw = CAMERA_DISPLAY_DEPTH * tanH * ar;
  float hh = CAMERA_DISPLAY_DEPTH * tanH;

  // Camera looks along +Z in local space.
  // Keep the display plane at z=1; FOV only changes its width and height.
  PhVector3f origin = xformPt(world, {0, 0, 0});
  PhVector3f p[4];
  p[0] = xformPt(world, {-hw, hh, CAMERA_DISPLAY_DEPTH});  // TL
  p[1] = xformPt(world, {hw, hh, CAMERA_DISPLAY_DEPTH});   // TR
  p[2] = xformPt(world, {hw, -hh, CAMERA_DISPLAY_DEPTH});  // BR
  p[3] = xformPt(world, {-hw, -hh, CAMERA_DISPLAY_DEPTH}); // BL

  batch.addFrustum(origin, p, LINE_WIDTH_PX, CAM_COLOR);

  // Fixed-size camera-up marker, independent of FOV.
  PhVector3f tc = (p[0] + p[1]) * 0.5f;
  PhVector3f right = worldAxis(world, 0);
  PhVector3f up = worldAxis(world, 1);

  const PhVector3f tri[3] = {
      tc + right * CAMERA_MARKER_HALF_WIDTH + up * CAMERA_MARKER_BASE_OFFSET,
      tc + up * CAMERA_MARKER_HEIGHT,
      tc - right * CAMERA_MARKER_HALF_WIDTH + up * CAMERA_MARKER_BASE_OFFSET,
  };
  const uint16_t indices[3] = {0, 1, 2};
  batch.addTriangles(tri, 3, indices, 3, CAM_COLOR);
}

static void buildDirectionalLightOverlay(const PhMatrix4f &world, float scale,
                                         PhGpuPrimitiveBatch &batch) {
  PhVector3f origin = worldPos(world);
  PhVector3f fwd = worldAxis(world, 2);
  PhVector3f right = worldAxis(world, 0);
  PhVector3f up = worldAxis(world, 1);

  float arrowLen = scale;
  float spread = scale * 0.35f;

  // 5 parallel arrows: center + 4 at spread corners
  const PhVector3f offsets[5] = {
      {0, 0, 0},
      right * spread + up * spread,
      right * spread - up * spread,
      -right * spread + up * spread,
      -right * spread - up * spread,
  };
  for (const auto &off : offsets)
    batch.addLine(origin + off, origin + off + fwd * arrowLen, LINE_WIDTH_PX,
                  LIGHT_COLOR);

  // Small cross at center arrowhead
  PhVector3f tip = origin + fwd * arrowLen;
  float cs = scale * 0.125f;
  batch.addLine(tip - right * cs, tip + right * cs, LINE_WIDTH_PX, LIGHT_COLOR);
  batch.addLine(tip - up * cs, tip + up * cs, LINE_WIDTH_PX, LIGHT_COLOR);
}

static void buildPointLightOverlay(const PhMatrix4f &world, float range,
                                   PhGpuPrimitiveBatch &batch) {
  PhVector3f center = worldPos(world);
  PhVector3f ax0 = worldAxis(world, 0);
  PhVector3f ax1 = worldAxis(world, 1);
  PhVector3f ax2 = worldAxis(world, 2);

  batch.addCircle(center, ax0, ax1, range, LINE_WIDTH_PX, LIGHT_COLOR);
  batch.addCircle(center, ax0, ax2, range, LINE_WIDTH_PX, LIGHT_COLOR);
  batch.addCircle(center, ax1, ax2, range, LINE_WIDTH_PX, LIGHT_COLOR);
}

static void buildSpotLightOverlay(const PhMatrix4f &world, float range,
                                  float spotAngle, PhGpuPrimitiveBatch &batch) {
  PhVector3f origin = worldPos(world);
  PhVector3f fwd = worldAxis(world, 2);
  PhVector3f right = worldAxis(world, 0);
  PhVector3f up = worldAxis(world, 1);

  float halfRad = spotAngle * (std::numbers::pi_v<float> / 180.0f);
  float coneRadius = range * std::tan(halfRad);
  PhVector3f coneCenter = origin + fwd * range;

  batch.addLine(origin, coneCenter, LINE_WIDTH_PX, SPOT_COLOR);
  for (int i = 0; i < 8; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / 8;
    PhVector3f rim = coneCenter + right * (std::cos(a) * coneRadius) +
                     up * (std::sin(a) * coneRadius);
    batch.addLine(origin, rim, LINE_WIDTH_PX, SPOT_COLOR);
  }
  batch.addCircle(coneCenter, right, up, coneRadius, LINE_WIDTH_PX, SPOT_COLOR);
}

// ---------- scene traversal ----------

static void collectComponents(PhNode3d *node,
                              std::vector<PhCameraComponent3d *> &cameras,
                              std::vector<PhLightComponent3d *> &lights) {
  if (!node || !node->isActiveInHierarchy())
    return;
  for (auto *c : node->getComponents<PhCameraComponent3d>())
    if (c && c->isEnabled())
      cameras.push_back(c);
  for (auto *l : node->getComponents<PhLightComponent3d>())
    if (l && l->isEnabled())
      lights.push_back(l);
  for (size_t i = 0; i < node->getChildCount(); i++)
    collectComponents(node->getChild(i), cameras, lights);
}

// ---------- Impl ----------

struct PhEditorOverlayRenderer::Impl {
  PhGpuPrimitiveBatch batch;
};

PhEditorOverlayRenderer::PhEditorOverlayRenderer()
    : _impl(std::make_unique<Impl>()) {}
PhEditorOverlayRenderer::~PhEditorOverlayRenderer() = default;

void PhEditorOverlayRenderer::render(PhGpuCommandBuffer &cb,
                                     const PhMatrix4f &viewProjection,
                                     const PhVector3f &camPos,
                                     float viewportWidth, float viewportHeight,
                                     PhNode3d *root,
                                     const PhCameraComponent3d *viewCamera) {
  if (!root || viewportWidth <= 0 || viewportHeight <= 0)
    return;

  std::vector<PhCameraComponent3d *> cameras;
  std::vector<PhLightComponent3d *> lights;
  collectComponents(root, cameras, lights);

  // Skip the view camera because its frustum is viewed from inside.
  cameras.erase(std::remove(cameras.begin(), cameras.end(), viewCamera),
                cameras.end());

  if (cameras.empty() && lights.empty())
    return;

  auto &batch = _impl->batch;
  batch.clear();

  for (auto *cam : cameras)
    buildCameraOverlay(cam, batch);

  using LT = PhLightComponent3d::LightType;
  for (auto *light : lights) {
    if (!light->getNode())
      continue;
    const PhMatrix4f &world = light->getNode()->getWorldMatrix();
    float scale =
        std::max((camPos - worldPos(world)).norm() * SCALE_FACTOR, 0.1f);
    if (light->getLightType() == LT::Spot) {
      buildSpotLightOverlay(world, light->getRange(), light->getSpotAngle(),
                            batch);
    } else if (light->getLightType() == LT::Directional) {
      buildDirectionalLightOverlay(world, scale, batch);
    } else {
      buildPointLightOverlay(world, light->getRange(), batch);
    }
  }

  batch.flush(cb, viewProjection, viewportWidth, viewportHeight);
}

void PhEditorOverlayRenderer::invalidate() { _impl->batch.invalidate(); }
