#include "PhGizmoRenderer.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuShader.hpp"
#include "PhGraphicsServer.hpp"
#include "PhLogger.hpp"
#include <cmath>
#include <cstring>
#include <vector>

// OgreMockup proportions
static constexpr int SEGMENTS = 8;
static constexpr int RING_SEGMENTS = 32;
static constexpr float SHAFT_START = 0.10f;
static constexpr float SHAFT_RADIUS = 0.025f;
static constexpr float SHAFT_END = 0.75f;
static constexpr float HEAD_RADIUS = 0.08f;
static constexpr float TOTAL_LENGTH = 1.00f;
static constexpr float CENTER_RADIUS = 0.055f;
static constexpr float RING_INNER_RADIUS = 0.68f;
static constexpr float RING_OUTER_RADIUS = 0.78f;
static constexpr float SCALE_FACTOR = 0.10f;
static constexpr float HIT_RADIUS_LOCAL = 0.18f;
// Drawable index layout:
//   0,1,2  = translate arrows (X,Y,Z)
//   3      = translate center sphere
//   4,5,6  = rotate rings (X,Y,Z)
//   7,8,9  = scale handles (X,Y,Z)
//   10     = scale center cube
static constexpr int NUM_DRAWABLES = 11;

static const PhVector3f AXIS_DIRS[3] = {
    {1.0f, 0.0f, 0.0f},
    {0.0f, 1.0f, 0.0f},
    {0.0f, 0.0f, 1.0f},
};

static const float AXIS_COLORS[3][4] = {
    {1.0f, 0.20f, 0.20f, 1.0f},
    {0.20f, 1.0f, 0.20f, 1.0f},
    {0.20f, 0.20f, 1.0f, 1.0f},
};

static const float HIGHLIGHT_COLOR[4] = {1.0f, 0.85f, 0.0f, 1.0f};
static const float CENTER_COLOR[4]    = {0.9f, 0.9f, 0.9f, 1.0f};

// Tangent bases for each ring plane (perpendicular to AXIS_DIRS[axis])
static const PhVector3f RING_TANGENT1[3] = {
    { 0.0f, 1.0f, 0.0f}, // X ring: YZ plane
    {-1.0f, 0.0f, 0.0f}, // Y ring: XZ plane (negated so CCW drag → positive Y rotation)
    { 1.0f, 0.0f, 0.0f}, // Z ring: XY plane
};
static const PhVector3f RING_TANGENT2[3] = {
    {0.0f, 0.0f, 1.0f}, // X ring: YZ plane
    {0.0f, 0.0f, 1.0f}, // Y ring: XZ plane
    {0.0f, 1.0f, 0.0f}, // Z ring: XY plane
};

struct GizmoVertex {
  float x, y, z;
};
static_assert(sizeof(GizmoVertex) == 12);

struct VertUniform {
  float mvp[16];
};
static_assert(sizeof(VertUniform) == 64);

struct FragUniform {
  float color[4];
};
static_assert(sizeof(FragUniform) == 16);

static PhVector3f rotateForAxis(const PhVector3f &v, int axis) {
  switch (axis) {
  case 0: return v;
  case 1: return PhVector3f(-v.y(), v.x(), v.z());
  case 2: return PhVector3f(-v.z(), v.y(), v.x());
  default: return v;
  }
}

static void buildArrowGeometry(int axis, std::vector<GizmoVertex> &verts,
                               std::vector<uint16_t> &indices) {
  const uint16_t base = static_cast<uint16_t>(verts.size());

  auto addVert = [&](float x, float y, float z) {
    PhVector3f p = rotateForAxis(PhVector3f(x, y, z), axis);
    verts.push_back({p.x(), p.y(), p.z()});
  };

  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * static_cast<float>(M_PI) / SEGMENTS;
    addVert(SHAFT_START, std::cos(a) * SHAFT_RADIUS, std::sin(a) * SHAFT_RADIUS);
  }
  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * static_cast<float>(M_PI) / SEGMENTS;
    addVert(SHAFT_END, std::cos(a) * SHAFT_RADIUS, std::sin(a) * SHAFT_RADIUS);
  }

  for (int i = 0; i < SEGMENTS; i++) {
    uint16_t i0 = base + i;
    uint16_t i1 = base + (i + 1) % SEGMENTS;
    uint16_t i2 = base + SEGMENTS + i;
    uint16_t i3 = base + SEGMENTS + (i + 1) % SEGMENTS;
    indices.insert(indices.end(), {i0, i2, i1, i1, i2, i3});
  }

  uint16_t coneBase = base + 2 * SEGMENTS;
  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * static_cast<float>(M_PI) / SEGMENTS;
    addVert(SHAFT_END, std::cos(a) * HEAD_RADIUS, std::sin(a) * HEAD_RADIUS);
  }

  uint16_t tipIdx = coneBase + SEGMENTS;
  addVert(TOTAL_LENGTH, 0.0f, 0.0f);

  for (int i = 0; i < SEGMENTS; i++) {
    uint16_t i0 = coneBase + i;
    uint16_t i1 = coneBase + (i + 1) % SEGMENTS;
    indices.insert(indices.end(), {i0, tipIdx, i1});
  }

  uint16_t coneCenterIdx = tipIdx + 1;
  addVert(SHAFT_END, 0.0f, 0.0f);
  for (int i = 0; i < SEGMENTS; i++) {
    uint16_t i0 = coneBase + (i + 1) % SEGMENTS;
    uint16_t i1 = coneBase + i;
    indices.insert(indices.end(), {coneCenterIdx, i0, i1});
  }
}

// Octahedron at origin for the center marker
static void buildCenterGeometry(std::vector<GizmoVertex> &verts,
                                std::vector<uint16_t> &indices) {
  const uint16_t base = static_cast<uint16_t>(verts.size());
  const float r = CENTER_RADIUS;

  verts.push_back({ r, 0, 0});
  verts.push_back({-r, 0, 0});
  verts.push_back({ 0, r, 0});
  verts.push_back({ 0,-r, 0});
  verts.push_back({ 0, 0, r});
  verts.push_back({ 0, 0,-r});

  uint16_t px=base+0, nx=base+1, py=base+2, ny=base+3, pz=base+4, nz=base+5;
  indices.insert(indices.end(), {
    px,py,pz,  px,pz,ny,  px,ny,nz,  px,nz,py,
    nx,pz,py,  nx,py,nz,  nx,nz,ny,  nx,ny,pz,
  });
}

// Flat annulus ring perpendicular to AXIS_DIRS[axis]
static void buildRingGeometry(int axis, std::vector<GizmoVertex> &verts,
                               std::vector<uint16_t> &indices) {
  const uint16_t base = static_cast<uint16_t>(verts.size());

  auto addVert = [&](float x, float y, float z) {
    PhVector3f p = rotateForAxis(PhVector3f(x, y, z), axis);
    verts.push_back({p.x(), p.y(), p.z()});
  };

  // Build ring in YZ plane (x=0), rotateForAxis moves it to the right plane
  for (int i = 0; i < RING_SEGMENTS; i++) {
    float a = i * 2.0f * static_cast<float>(M_PI) / RING_SEGMENTS;
    float c = std::cos(a), s = std::sin(a);
    addVert(0.0f, c * RING_OUTER_RADIUS, s * RING_OUTER_RADIUS);
    addVert(0.0f, c * RING_INNER_RADIUS, s * RING_INNER_RADIUS);
  }

  for (int i = 0; i < RING_SEGMENTS; i++) {
    int next = (i + 1) % RING_SEGMENTS;
    uint16_t o0 = base + i * 2;
    uint16_t i0 = base + i * 2 + 1;
    uint16_t o1 = base + next * 2;
    uint16_t i1 = base + next * 2 + 1;
    indices.insert(indices.end(), {o0, i0, o1, i0, i1, o1});
  }
}

// Arrow shaft + cube tip for scale handle
static void buildScaleHandleGeometry(int axis, std::vector<GizmoVertex> &verts,
                                     std::vector<uint16_t> &indices) {
  const uint16_t base = static_cast<uint16_t>(verts.size());

  auto addVert = [&](float x, float y, float z) {
    PhVector3f p = rotateForAxis(PhVector3f(x, y, z), axis);
    verts.push_back({p.x(), p.y(), p.z()});
  };

  // Shaft (same as translate)
  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * static_cast<float>(M_PI) / SEGMENTS;
    addVert(SHAFT_START, std::cos(a) * SHAFT_RADIUS, std::sin(a) * SHAFT_RADIUS);
  }
  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * static_cast<float>(M_PI) / SEGMENTS;
    addVert(SHAFT_END, std::cos(a) * SHAFT_RADIUS, std::sin(a) * SHAFT_RADIUS);
  }
  for (int i = 0; i < SEGMENTS; i++) {
    uint16_t i0 = base + i;
    uint16_t i1 = base + (i + 1) % SEGMENTS;
    uint16_t i2 = base + SEGMENTS + i;
    uint16_t i3 = base + SEGMENTS + (i + 1) % SEGMENTS;
    indices.insert(indices.end(), {i0, i2, i1, i1, i2, i3});
  }

  // Cube at tip
  const uint16_t cb = static_cast<uint16_t>(verts.size());
  const float ch = HEAD_RADIUS;
  const float cx = (SHAFT_END + TOTAL_LENGTH) * 0.5f;
  const float cs = (TOTAL_LENGTH - SHAFT_END) * 0.5f;

  addVert(cx - cs, -ch, -ch);
  addVert(cx + cs, -ch, -ch);
  addVert(cx + cs,  ch, -ch);
  addVert(cx - cs,  ch, -ch);
  addVert(cx - cs, -ch,  ch);
  addVert(cx + cs, -ch,  ch);
  addVert(cx + cs,  ch,  ch);
  addVert(cx - cs,  ch,  ch);

  auto c = [&](int i) -> uint16_t { return static_cast<uint16_t>(cb + i); };
  indices.insert(indices.end(), {
    c(0),c(1),c(2), c(0),c(2),c(3),
    c(4),c(6),c(5), c(4),c(7),c(6),
    c(0),c(4),c(5), c(0),c(5),c(1),
    c(2),c(6),c(7), c(2),c(7),c(3),
    c(0),c(3),c(7), c(0),c(7),c(4),
    c(1),c(5),c(6), c(1),c(6),c(2),
  });
}

// Small cube at origin for scale center
static void buildScaleCenterGeometry(std::vector<GizmoVertex> &verts,
                                     std::vector<uint16_t> &indices) {
  const uint16_t base = static_cast<uint16_t>(verts.size());
  const float r = CENTER_RADIUS * 1.5f;

  verts.push_back({-r,-r,-r}); verts.push_back({ r,-r,-r});
  verts.push_back({ r, r,-r}); verts.push_back({-r, r,-r});
  verts.push_back({-r,-r, r}); verts.push_back({ r,-r, r});
  verts.push_back({ r, r, r}); verts.push_back({-r, r, r});

  auto b = [&](int i) -> uint16_t { return static_cast<uint16_t>(base + i); };
  indices.insert(indices.end(), {
    b(0),b(1),b(2), b(0),b(2),b(3),
    b(4),b(6),b(5), b(4),b(7),b(6),
    b(0),b(4),b(5), b(0),b(5),b(1),
    b(2),b(6),b(7), b(2),b(7),b(3),
    b(0),b(3),b(7), b(0),b(7),b(4),
    b(1),b(5),b(6), b(1),b(6),b(2),
  });
}

// Returns parameter t along axisDir from axisOrigin at closest point to ray.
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

struct PhGizmoRenderer::Impl {
  GizmoMode mode = GizmoMode::Translate;

  std::unique_ptr<PhGpuShader> gpuShader;
  std::shared_ptr<PhGpuPipeline> pipeline;

  std::unique_ptr<PhGpuBuffer> vertexBuffers[NUM_DRAWABLES];
  std::unique_ptr<PhGpuBuffer> indexBuffers[NUM_DRAWABLES];
  uint32_t indexCounts[NUM_DRAWABLES] = {};
  bool geometryReady = false;
};

PhGizmoRenderer::PhGizmoRenderer() : _impl(std::make_unique<Impl>()) {}
PhGizmoRenderer::~PhGizmoRenderer() = default;

void PhGizmoRenderer::setMode(GizmoMode mode) { _impl->mode = mode; }
GizmoMode PhGizmoRenderer::getMode() const { return _impl->mode; }

int PhGizmoRenderer::hitTest(const PhVector3f &rayOrigin,
                             const PhVector3f &rayDir,
                             const PhVector3f &gizmoPos,
                             const PhVector3f &camPos) const {
  float scale = (camPos - gizmoPos).norm() * SCALE_FACTOR;

  if (_impl->mode == GizmoMode::Rotate) {
    int bestAxis = -1;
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
        if (bestAxis < 0 || t < bestT) {
          bestAxis = a;
          bestT = t;
        }
      }
    }
    return bestAxis;
  }

  // Translate and Scale: closest-point-to-axis hit test
  float hitRadius = scale * HIT_RADIUS_LOCAL;
  int bestAxis = -1;
  float bestDist = hitRadius;

  for (int a = 0; a < 3; a++) {
    float t = closestAxisParam(rayOrigin, rayDir, gizmoPos, AXIS_DIRS[a]);

    if (t < scale * 0.05f || t > scale * TOTAL_LENGTH * 1.1f)
      continue;

    PhVector3f axisPoint = gizmoPos + AXIS_DIRS[a] * t;
    float s = (axisPoint - rayOrigin).dot(rayDir);
    if (s < 0.0f)
      continue;
    PhVector3f rayPoint = rayOrigin + rayDir * s;

    float dist = (axisPoint - rayPoint).norm();
    if (dist < bestDist) {
      bestDist = dist;
      bestAxis = a;
    }
  }
  return bestAxis;
}

float PhGizmoRenderer::axisParam(const PhVector3f &rayOrigin,
                                  const PhVector3f &rayDir,
                                  const PhVector3f &gizmoPos, int axis) const {
  return closestAxisParam(rayOrigin, rayDir, gizmoPos, AXIS_DIRS[axis]);
}

float PhGizmoRenderer::angleParam(const PhVector3f &rayOrigin,
                                   const PhVector3f &rayDir,
                                   const PhVector3f &gizmoPos, int axis) const {
  float denom = AXIS_DIRS[axis].dot(rayDir);
  if (std::abs(denom) < 1e-6f)
    return 0.0f;
  float t = AXIS_DIRS[axis].dot(gizmoPos - rayOrigin) / denom;
  PhVector3f P = rayOrigin + rayDir * t;
  PhVector3f local = P - gizmoPos;
  float u = RING_TANGENT1[axis].dot(local);
  float v = RING_TANGENT2[axis].dot(local);
  return std::atan2(v, u);
}

bool PhGizmoRenderer::ensurePipeline() {
  if (_impl->pipeline)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) {
    PH_LOG_ERROR("PhGizmoRenderer: no graphics server");
    return false;
  }
  auto *device = gs->getDevice();

  auto gpuShader = device->newShader();
  if (!gpuShader->loadVertexSpirvFromFile("exe://shader/gizmo.vert.spv")) {
    PH_LOG_ERROR("PhGizmoRenderer: failed to load gizmo.vert.spv");
    return false;
  }
  if (!gpuShader->loadFragmentSpirvFromFile("exe://shader/gizmo.frag.spv")) {
    PH_LOG_ERROR("PhGizmoRenderer: failed to load gizmo.frag.spv");
    return false;
  }

  gpuShader->setVertexUniformBufferCount(1);   // set=1: MVP
  gpuShader->setFragmentSamplerCount(0);
  gpuShader->setFragmentUniformBufferCount(1); // set=3: color
  if (!gpuShader->create() || !gpuShader->isValid()) {
    PH_LOG_ERROR("PhGizmoRenderer: shader create failed");
    return false;
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = gpuShader.get();
  desc.vertexAttributes = {{0, 0, PhGpuVertexFormat::Float3, 0}};
  desc.vertexBindings = {{0, 12, PhGpuVertexInputRate::Vertex}};
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {PhGpuTextureFormat::RGBA8};
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  desc.cullMode = false;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhGizmoRenderer: pipeline create failed");
    return false;
  }

  _impl->gpuShader = std::move(gpuShader);
  _impl->pipeline = std::move(pipeline);
  PH_LOG_INFO("PhGizmoRenderer: pipeline ready");
  return true;
}

bool PhGizmoRenderer::buildGeometry() {
  if (_impl->geometryReady)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) {
    PH_LOG_ERROR("PhGizmoRenderer::buildGeometry: no graphics server");
    return false;
  }
  auto *device = gs->getDevice();

  auto uploadDrawable = [&](int idx, std::vector<GizmoVertex> &verts,
                             std::vector<uint16_t> &idxs) -> bool {
    auto vb = device->newBuffer();
    vb->setType(PhGpuBufferType::Vertex);
    vb->setUsage(PhGpuBufferUsage::Static);
    vb->setSize(static_cast<uint32_t>(verts.size() * sizeof(GizmoVertex)));
    if (!vb->create() ||
        !vb->update(PhByteArray(reinterpret_cast<const uint8_t *>(verts.data()),
                                verts.size() * sizeof(GizmoVertex)))) {
      PH_LOG_ERROR("PhGizmoRenderer: VB failed (idx {})", idx);
      return false;
    }

    auto ib = device->newBuffer();
    ib->setType(PhGpuBufferType::Index);
    ib->setUsage(PhGpuBufferUsage::Static);
    ib->setSize(static_cast<uint32_t>(idxs.size() * sizeof(uint16_t)));
    if (!ib->create() ||
        !ib->update(PhByteArray(reinterpret_cast<const uint8_t *>(idxs.data()),
                                idxs.size() * sizeof(uint16_t)))) {
      PH_LOG_ERROR("PhGizmoRenderer: IB failed (idx {})", idx);
      return false;
    }

    _impl->vertexBuffers[idx] = std::move(vb);
    _impl->indexBuffers[idx] = std::move(ib);
    _impl->indexCounts[idx] = static_cast<uint32_t>(idxs.size());
    return true;
  };

  // 0,1,2: translate arrows
  for (int a = 0; a < 3; a++) {
    std::vector<GizmoVertex> verts;
    std::vector<uint16_t> idxs;
    buildArrowGeometry(a, verts, idxs);
    if (!uploadDrawable(a, verts, idxs))
      return false;
  }

  // 3: translate center sphere
  {
    std::vector<GizmoVertex> verts;
    std::vector<uint16_t> idxs;
    buildCenterGeometry(verts, idxs);
    if (!uploadDrawable(3, verts, idxs))
      return false;
  }

  // 4,5,6: rotate rings
  for (int a = 0; a < 3; a++) {
    std::vector<GizmoVertex> verts;
    std::vector<uint16_t> idxs;
    buildRingGeometry(a, verts, idxs);
    if (!uploadDrawable(4 + a, verts, idxs))
      return false;
  }

  // 7,8,9: scale handles
  for (int a = 0; a < 3; a++) {
    std::vector<GizmoVertex> verts;
    std::vector<uint16_t> idxs;
    buildScaleHandleGeometry(a, verts, idxs);
    if (!uploadDrawable(7 + a, verts, idxs))
      return false;
  }

  // 10: scale center cube
  {
    std::vector<GizmoVertex> verts;
    std::vector<uint16_t> idxs;
    buildScaleCenterGeometry(verts, idxs);
    if (!uploadDrawable(10, verts, idxs))
      return false;
  }

  _impl->geometryReady = true;
  PH_LOG_INFO("PhGizmoRenderer: geometry ready");
  return true;
}

void PhGizmoRenderer::render(PhGpuCommandBuffer &cb, const PhMatrix4f &vp,
                              const PhVector3f &gizmoPos,
                              const PhVector3f &camPos, int highlightAxis) {
  if (!ensurePipeline() || !_impl->geometryReady)
    return;

  float scale = (camPos - gizmoPos).norm() * SCALE_FACTOR;

  PhMatrix4f model = PhMatrix4f::Identity();
  model(0, 0) = scale;
  model(1, 1) = scale;
  model(2, 2) = scale;
  model(0, 3) = gizmoPos.x();
  model(1, 3) = gizmoPos.y();
  model(2, 3) = gizmoPos.z();

  PhMatrix4f mvp = vp * model;

  VertUniform vu{};
  std::memcpy(vu.mvp, mvp.data(), sizeof(float) * 16);

  cb.bindGraphicsPipeline(*_impl->pipeline);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&vu), sizeof(vu)));

  auto drawAxis = [&](int drawableIdx, int axisIdx) {
    const float *c = (axisIdx == highlightAxis) ? HIGHLIGHT_COLOR : AXIS_COLORS[axisIdx];
    FragUniform fu{};
    std::memcpy(fu.color, c, sizeof(float) * 4);
    cb.pushFragmentUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&fu), sizeof(fu)));
    cb.bindVertexBuffer(0, *_impl->vertexBuffers[drawableIdx]);
    cb.bindIndexBuffer(*_impl->indexBuffers[drawableIdx], 0, true);
    cb.drawIndexed(_impl->indexCounts[drawableIdx]);
  };

  auto drawCenter = [&](int drawableIdx, const float *color) {
    FragUniform fu{};
    std::memcpy(fu.color, color, sizeof(float) * 4);
    cb.pushFragmentUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&fu), sizeof(fu)));
    cb.bindVertexBuffer(0, *_impl->vertexBuffers[drawableIdx]);
    cb.bindIndexBuffer(*_impl->indexBuffers[drawableIdx], 0, true);
    cb.drawIndexed(_impl->indexCounts[drawableIdx]);
  };

  switch (_impl->mode) {
  case GizmoMode::Translate:
    for (int a = 0; a < 3; a++)
      drawAxis(a, a);
    drawCenter(3, CENTER_COLOR);
    break;
  case GizmoMode::Rotate:
    for (int a = 0; a < 3; a++)
      drawAxis(4 + a, a);
    break;
  case GizmoMode::Scale:
    for (int a = 0; a < 3; a++)
      drawAxis(7 + a, a);
    drawCenter(10, CENTER_COLOR);
    break;
  }
}

void PhGizmoRenderer::invalidate() {
  _impl->pipeline.reset();
  _impl->gpuShader.reset();
  for (int a = 0; a < NUM_DRAWABLES; a++) {
    _impl->vertexBuffers[a].reset();
    _impl->indexBuffers[a].reset();
    _impl->indexCounts[a] = 0;
  }
  _impl->geometryReady = false;
}
