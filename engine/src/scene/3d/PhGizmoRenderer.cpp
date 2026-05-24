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
static constexpr float SHAFT_START = 0.10f;
static constexpr float SHAFT_RADIUS = 0.025f;
static constexpr float SHAFT_END = 0.75f;
static constexpr float HEAD_RADIUS = 0.08f;
static constexpr float TOTAL_LENGTH = 1.00f;
static constexpr float CENTER_RADIUS = 0.055f;
static constexpr float SCALE_FACTOR = 0.10f;
static constexpr float HIT_RADIUS_LOCAL = 0.18f;
static constexpr int NUM_DRAWABLES = 4; // 3 axes + 1 center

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

  // Shaft: base ring and top ring
  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * static_cast<float>(M_PI) / SEGMENTS;
    addVert(SHAFT_START, std::cos(a) * SHAFT_RADIUS, std::sin(a) * SHAFT_RADIUS);
  }
  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * static_cast<float>(M_PI) / SEGMENTS;
    addVert(SHAFT_END, std::cos(a) * SHAFT_RADIUS, std::sin(a) * SHAFT_RADIUS);
  }

  // Shaft side quads
  for (int i = 0; i < SEGMENTS; i++) {
    uint16_t i0 = base + i;
    uint16_t i1 = base + (i + 1) % SEGMENTS;
    uint16_t i2 = base + SEGMENTS + i;
    uint16_t i3 = base + SEGMENTS + (i + 1) % SEGMENTS;
    indices.insert(indices.end(), {i0, i2, i1, i1, i2, i3});
  }

  // Cone base ring
  uint16_t coneBase = base + 2 * SEGMENTS;
  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * static_cast<float>(M_PI) / SEGMENTS;
    addVert(SHAFT_END, std::cos(a) * HEAD_RADIUS, std::sin(a) * HEAD_RADIUS);
  }

  // Cone tip
  uint16_t tipIdx = coneBase + SEGMENTS;
  addVert(TOTAL_LENGTH, 0.0f, 0.0f);

  // Cone sides
  for (int i = 0; i < SEGMENTS; i++) {
    uint16_t i0 = coneBase + i;
    uint16_t i1 = coneBase + (i + 1) % SEGMENTS;
    indices.insert(indices.end(), {i0, tipIdx, i1});
  }

  // Cone base cap
  uint16_t coneCenterIdx = tipIdx + 1;
  addVert(SHAFT_END, 0.0f, 0.0f);
  for (int i = 0; i < SEGMENTS; i++) {
    uint16_t i0 = coneBase + (i + 1) % SEGMENTS;
    uint16_t i1 = coneBase + i;
    indices.insert(indices.end(), {coneCenterIdx, i0, i1});
  }
}

// Returns parameter t along axisDir from axisOrigin at closest point to ray.
// Derived from minimizing |axisOrigin + t*axisDir - rayOrigin - s*rayDir|^2.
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

  // 8 faces of the octahedron: +X, -X, +Y, -Y halves
  uint16_t px=base+0, nx=base+1, py=base+2, ny=base+3, pz=base+4, nz=base+5;
  indices.insert(indices.end(), {
    px,py,pz,  px,pz,ny,  px,ny,nz,  px,nz,py,
    nx,pz,py,  nx,py,nz,  nx,nz,ny,  nx,ny,pz,
  });
}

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
  std::unique_ptr<PhGpuShader> gpuShader;
  std::shared_ptr<PhGpuPipeline> pipeline;

  std::unique_ptr<PhGpuBuffer> vertexBuffers[NUM_DRAWABLES];
  std::unique_ptr<PhGpuBuffer> indexBuffers[NUM_DRAWABLES];
  uint32_t indexCounts[NUM_DRAWABLES] = {};
  bool geometryReady = false;
};

PhGizmoRenderer::PhGizmoRenderer() : _impl(std::make_unique<Impl>()) {}
PhGizmoRenderer::~PhGizmoRenderer() = default;

int PhGizmoRenderer::hitTest(const PhVector3f &rayOrigin,
                             const PhVector3f &rayDir,
                             const PhVector3f &gizmoPos,
                             const PhVector3f &camPos) const {
  float scale = (camPos - gizmoPos).norm() * SCALE_FACTOR;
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

bool PhGizmoRenderer::ensurePipeline() {
  if (_impl->pipeline)
    return true;

  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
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

  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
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

  for (int a = 0; a < 3; a++) {
    std::vector<GizmoVertex> verts;
    std::vector<uint16_t> idxs;
    buildArrowGeometry(a, verts, idxs);
    if (!uploadDrawable(a, verts, idxs))
      return false;
  }

  // Center sphere (index 3)
  {
    std::vector<GizmoVertex> verts;
    std::vector<uint16_t> idxs;
    buildCenterGeometry(verts, idxs);
    if (!uploadDrawable(3, verts, idxs))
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

  // Draw 3 axis arrows
  for (int a = 0; a < 3; a++) {
    const float *c = (a == highlightAxis) ? HIGHLIGHT_COLOR : AXIS_COLORS[a];
    FragUniform fu{};
    std::memcpy(fu.color, c, sizeof(float) * 4);
    cb.pushFragmentUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&fu), sizeof(fu)));
    cb.bindVertexBuffer(0, *_impl->vertexBuffers[a]);
    cb.bindIndexBuffer(*_impl->indexBuffers[a], 0, true);
    cb.drawIndexed(_impl->indexCounts[a]);
  }

  // Draw center sphere (white)
  static constexpr float CENTER_COLOR[4] = {0.9f, 0.9f, 0.9f, 1.0f};
  FragUniform cfu{};
  std::memcpy(cfu.color, CENTER_COLOR, sizeof(float) * 4);
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&cfu), sizeof(cfu)));
  cb.bindVertexBuffer(0, *_impl->vertexBuffers[3]);
  cb.bindIndexBuffer(*_impl->indexBuffers[3], 0, true);
  cb.drawIndexed(_impl->indexCounts[3]);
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
