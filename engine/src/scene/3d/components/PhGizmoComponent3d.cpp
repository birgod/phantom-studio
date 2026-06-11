#include "PhGizmoComponent3d.hpp"
#include "PhByteArray.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhCommandServer.hpp"
#include "PhDebugDraw.hpp"
#include "PhEngine.hpp"
#include "PhEvent.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuShader.hpp"
#include "PhGraphicsServer.hpp"
#include "PhLogger.hpp"
#include "PhNode3d.hpp"
#include "PhQuaternion.hpp"
#include "PhReflectionArchive.hpp"
#include "PhScene3d.hpp"
#include "PhSetPropertyCommand.hpp"
#include <cmath>
#include <cstring>
#include <numbers>
#include <vector>

// ---------------------------------------------------------------------------
// Constants (same proportions as the original PhGizmoRenderer)
// ---------------------------------------------------------------------------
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

// drawable index layout:
//   0,1,2 = translate arrows (X,Y,Z)
//   3     = translate center sphere
//   4,5,6 = rotate rings (X,Y,Z)
//   7,8,9 = scale handles (X,Y,Z)
//   10    = scale center cube
static constexpr int NUM_DRAWABLES = 11;

static const PhVector3f AXIS_DIRS[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};

static const float AXIS_COLORS[3][4] = {
    {1.0f, 0.20f, 0.20f, 1.0f},
    {0.20f, 1.0f, 0.20f, 1.0f},
    {0.20f, 0.20f, 1.0f, 1.0f},
};
static const float HIGHLIGHT_COLOR[4] = {1.0f, 0.85f, 0.0f, 1.0f};
static const float CENTER_COLOR[4] = {0.9f, 0.9f, 0.9f, 1.0f};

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

using GizmoVertex = PhDebugDraw::Vertex;

struct VertUniform {
  float mvp[16];
};
static_assert(sizeof(VertUniform) == 64);
struct FragUniform {
  float color[4];
};
static_assert(sizeof(FragUniform) == 16);

// ---------------------------------------------------------------------------
// Geometry helpers
// ---------------------------------------------------------------------------
static PhVector3f rotateForAxis(const PhVector3f &v, int axis) {
  switch (axis) {
  case 0:
    return v;
  case 1:
    return PhVector3f(-v.y(), v.x(), v.z());
  case 2:
    return PhVector3f(-v.z(), v.y(), v.x());
  default:
    return v;
  }
}

static void buildArrowGeometry(int axis, std::vector<GizmoVertex> &verts,
                               std::vector<uint16_t> &indices) {
  const uint16_t base = static_cast<uint16_t>(verts.size());
  auto addVert = [&](float x, float y, float z) {
    PhVector3f p = rotateForAxis({x, y, z}, axis);
    verts.push_back({p.x(), p.y(), p.z()});
  };

  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / SEGMENTS;
    addVert(SHAFT_START, std::cos(a) * SHAFT_RADIUS,
            std::sin(a) * SHAFT_RADIUS);
  }
  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / SEGMENTS;
    addVert(SHAFT_END, std::cos(a) * SHAFT_RADIUS, std::sin(a) * SHAFT_RADIUS);
  }
  for (int i = 0; i < SEGMENTS; i++) {
    uint16_t i0 = base + i, i1 = base + (i + 1) % SEGMENTS;
    uint16_t i2 = base + SEGMENTS + i,
             i3 = base + SEGMENTS + (i + 1) % SEGMENTS;
    indices.insert(indices.end(), {i0, i2, i1, i1, i2, i3});
  }

  uint16_t coneBase = base + 2 * SEGMENTS;
  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / SEGMENTS;
    addVert(SHAFT_END, std::cos(a) * HEAD_RADIUS, std::sin(a) * HEAD_RADIUS);
  }
  uint16_t tipIdx = coneBase + SEGMENTS;
  addVert(TOTAL_LENGTH, 0, 0);
  for (int i = 0; i < SEGMENTS; i++) {
    auto i0 = static_cast<uint16_t>(coneBase + i);
    auto i1 = static_cast<uint16_t>(coneBase + (i + 1) % SEGMENTS);
    indices.insert(indices.end(), {i0, tipIdx, i1});
  }
  uint16_t coneCenterIdx = tipIdx + 1;
  addVert(SHAFT_END, 0, 0);
  for (int i = 0; i < SEGMENTS; i++) {
    auto i0 = static_cast<uint16_t>(coneBase + i);
    auto i1 = static_cast<uint16_t>(coneBase + (i + 1) % SEGMENTS);
    indices.insert(indices.end(), {coneCenterIdx, i1, i0});
  }
}

static void buildCenterGeometry(std::vector<GizmoVertex> &verts,
                                std::vector<uint16_t> &indices) {
  const uint16_t base = static_cast<uint16_t>(verts.size());
  const float r = CENTER_RADIUS;
  verts.insert(
      verts.end(),
      {{r, 0, 0}, {-r, 0, 0}, {0, r, 0}, {0, -r, 0}, {0, 0, r}, {0, 0, -r}});
  uint16_t px = base, nx = base + 1, py = base + 2, ny = base + 3,
           pz = base + 4, nz = base + 5;
  indices.insert(indices.end(),
                 {
                     px, py, pz, px, pz, ny, px, ny, nz, px, nz, py,
                     nx, pz, py, nx, py, nz, nx, nz, ny, nx, ny, pz,
                 });
}

static void buildRingGeometry(int axis, std::vector<GizmoVertex> &verts,
                              std::vector<uint16_t> &indices) {
  const uint16_t base = static_cast<uint16_t>(verts.size());
  auto addVert = [&](float x, float y, float z) {
    PhVector3f p = rotateForAxis({x, y, z}, axis);
    verts.push_back({p.x(), p.y(), p.z()});
  };
  for (int i = 0; i < RING_SEGMENTS; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / RING_SEGMENTS;
    float c = std::cos(a), s = std::sin(a);
    addVert(0, c * RING_OUTER_RADIUS, s * RING_OUTER_RADIUS);
    addVert(0, c * RING_INNER_RADIUS, s * RING_INNER_RADIUS);
  }
  for (int i = 0; i < RING_SEGMENTS; i++) {
    int next = (i + 1) % RING_SEGMENTS;
    uint16_t o0 = base + i * 2, i0 = base + i * 2 + 1, o1 = base + next * 2,
             i1 = base + next * 2 + 1;
    indices.insert(indices.end(), {o0, i0, o1, i0, i1, o1});
  }
}

static void buildScaleHandleGeometry(int axis, std::vector<GizmoVertex> &verts,
                                     std::vector<uint16_t> &indices) {
  const uint16_t base = static_cast<uint16_t>(verts.size());
  auto addVert = [&](float x, float y, float z) {
    PhVector3f p = rotateForAxis({x, y, z}, axis);
    verts.push_back({p.x(), p.y(), p.z()});
  };
  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / SEGMENTS;
    addVert(SHAFT_START, std::cos(a) * SHAFT_RADIUS,
            std::sin(a) * SHAFT_RADIUS);
  }
  for (int i = 0; i < SEGMENTS; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / SEGMENTS;
    addVert(SHAFT_END, std::cos(a) * SHAFT_RADIUS, std::sin(a) * SHAFT_RADIUS);
  }
  for (int i = 0; i < SEGMENTS; i++) {
    uint16_t i0 = base + i, i1 = base + (i + 1) % SEGMENTS;
    uint16_t i2 = base + SEGMENTS + i,
             i3 = base + SEGMENTS + (i + 1) % SEGMENTS;
    indices.insert(indices.end(), {i0, i2, i1, i1, i2, i3});
  }
  const uint16_t cb = static_cast<uint16_t>(verts.size());
  const float ch = HEAD_RADIUS;
  const float cx = (SHAFT_END + TOTAL_LENGTH) * 0.5f;
  const float cs = (TOTAL_LENGTH - SHAFT_END) * 0.5f;
  addVert(cx - cs, -ch, -ch);
  addVert(cx + cs, -ch, -ch);
  addVert(cx + cs, ch, -ch);
  addVert(cx - cs, ch, -ch);
  addVert(cx - cs, -ch, ch);
  addVert(cx + cs, -ch, ch);
  addVert(cx + cs, ch, ch);
  addVert(cx - cs, ch, ch);
  auto c = [&](int i) -> uint16_t { return static_cast<uint16_t>(cb + i); };
  indices.insert(indices.end(),
                 {
                     c(0), c(1), c(2), c(0), c(2), c(3), c(4), c(6), c(5),
                     c(4), c(7), c(6), c(0), c(4), c(5), c(0), c(5), c(1),
                     c(2), c(6), c(7), c(2), c(7), c(3), c(0), c(3), c(7),
                     c(0), c(7), c(4), c(1), c(5), c(6), c(1), c(6), c(2),
                 });
}

static void buildScaleCenterGeometry(std::vector<GizmoVertex> &verts,
                                     std::vector<uint16_t> &indices) {
  const float r = CENTER_RADIUS * 1.5f;
  PhDebugDraw::appendBox(verts, indices, {0, 0, 0}, {r, r, r},
                         SHAFT_RADIUS * 0.5f);
}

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

  std::unique_ptr<PhGpuShader> gpuShader;
  std::shared_ptr<PhGpuPipeline> pipeline;

  std::unique_ptr<PhGpuBuffer> vertexBuffers[NUM_DRAWABLES];
  std::unique_ptr<PhGpuBuffer> indexBuffers[NUM_DRAWABLES];
  uint32_t indexCounts[NUM_DRAWABLES] = {};
  bool geometryReady = false;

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

void PhGizmoComponent3d::onStart() { buildGeometry(); }

void PhGizmoComponent3d::onStop() { invalidateGpu(); }

// ---------------------------------------------------------------------------
// GPU resource management
// ---------------------------------------------------------------------------
bool PhGizmoComponent3d::ensurePipeline() {
  if (_impl->pipeline)
    return true;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) {
    PH_LOG_ERROR("PhGizmoComponent3d: no graphics server");
    return false;
  }
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/gizmo.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile("exe://shader/gizmo.frag.spv")) {
    PH_LOG_ERROR("PhGizmoComponent3d: failed to load gizmo shaders");
    return false;
  }
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(0);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid()) {
    PH_LOG_ERROR("PhGizmoComponent3d: shader create failed");
    return false;
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.vertexAttributes = {{0, 0, PhGpuVertexFormat::Float3, 0}};
  desc.vertexBindings = {{0, 12, PhGpuVertexInputRate::Vertex}};
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {PhGpuTextureFormat::RGBA8};
  desc.sampleCount = gs->getMsaaSampleCount();
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  desc.cullMode = false;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhGizmoComponent3d: pipeline create failed");
    return false;
  }

  _impl->gpuShader = std::move(shader);
  _impl->pipeline = std::move(pipeline);
  return true;
}

bool PhGizmoComponent3d::buildGeometry() {
  if (_impl->geometryReady)
    return true;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto upload = [&](int idx, std::vector<GizmoVertex> &v,
                    std::vector<uint16_t> &ix) -> bool {
    auto vb = device->newBuffer();
    vb->setType(PhGpuBufferType::Vertex);
    vb->setUsage(PhGpuBufferUsage::Static);
    vb->setSize(static_cast<uint32_t>(v.size() * sizeof(GizmoVertex)));
    if (!vb->create() ||
        !vb->update(PhByteArray(reinterpret_cast<const uint8_t *>(v.data()),
                                v.size() * sizeof(GizmoVertex))))
      return false;

    auto ib = device->newBuffer();
    ib->setType(PhGpuBufferType::Index);
    ib->setUsage(PhGpuBufferUsage::Static);
    ib->setSize(static_cast<uint32_t>(ix.size() * sizeof(uint16_t)));
    if (!ib->create() ||
        !ib->update(PhByteArray(reinterpret_cast<const uint8_t *>(ix.data()),
                                ix.size() * sizeof(uint16_t))))
      return false;

    _impl->vertexBuffers[idx] = std::move(vb);
    _impl->indexBuffers[idx] = std::move(ib);
    _impl->indexCounts[idx] = static_cast<uint32_t>(ix.size());
    return true;
  };

  for (int a = 0; a < 3; a++) {
    std::vector<GizmoVertex> v;
    std::vector<uint16_t> ix;
    buildArrowGeometry(a, v, ix);
    if (!upload(a, v, ix))
      return false;
  }
  {
    std::vector<GizmoVertex> v;
    std::vector<uint16_t> ix;
    buildCenterGeometry(v, ix);
    if (!upload(3, v, ix))
      return false;
  }
  for (int a = 0; a < 3; a++) {
    std::vector<GizmoVertex> v;
    std::vector<uint16_t> ix;
    buildRingGeometry(a, v, ix);
    if (!upload(4 + a, v, ix))
      return false;
  }
  for (int a = 0; a < 3; a++) {
    std::vector<GizmoVertex> v;
    std::vector<uint16_t> ix;
    buildScaleHandleGeometry(a, v, ix);
    if (!upload(7 + a, v, ix))
      return false;
  }
  {
    std::vector<GizmoVertex> v;
    std::vector<uint16_t> ix;
    buildScaleCenterGeometry(v, ix);
    if (!upload(10, v, ix))
      return false;
  }

  _impl->geometryReady = true;
  return true;
}

void PhGizmoComponent3d::invalidateGpu() {
  _impl->pipeline.reset();
  _impl->gpuShader.reset();
  for (int i = 0; i < NUM_DRAWABLES; i++) {
    _impl->vertexBuffers[i].reset();
    _impl->indexBuffers[i].reset();
    _impl->indexCounts[i] = 0;
  }
  _impl->geometryReady = false;
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
void PhGizmoComponent3d::render(PhGpuCommandBuffer &cb, const PhMatrix4f &vp,
                                const PhVector3f &cameraPos) {
  if (!ensurePipeline() || !buildGeometry())
    return;
  if (!getNode())
    return;

  PhMatrix4f world = getNode()->getWorldMatrix();
  PhVector3f gizmoPos(world(0, 3), world(1, 3), world(2, 3));
  float scale = (cameraPos - gizmoPos).norm() * SCALE_FACTOR;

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

  const int hi = _impl->highlightAxis;

  auto drawIdx = [&](int drawableIdx, int axisIdx) {
    FragUniform fu{};
    std::memcpy(fu.color,
                axisIdx == hi ? HIGHLIGHT_COLOR : AXIS_COLORS[axisIdx],
                sizeof(float) * 4);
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
      drawIdx(a, a);
    drawCenter(3, CENTER_COLOR);
    break;
  case GizmoMode::Rotate:
    for (int a = 0; a < 3; a++)
      drawIdx(4 + a, a);
    break;
  case GizmoMode::Scale:
    for (int a = 0; a < 3; a++)
      drawIdx(7 + a, a);
    drawCenter(10, CENTER_COLOR);
    break;
  }
}

// ---------------------------------------------------------------------------
// Ray computation
// ---------------------------------------------------------------------------
std::pair<PhVector3f, PhVector3f>
PhGizmoComponent3d::computeRay(float screenX, float screenY) const {
  auto *node = getNode();
  if (!node)
    return {{}, {}};
  auto *scene3d = static_cast<PhScene3d *>(node->getScene());
  if (!scene3d)
    return {{}, {}};
  auto *cam = scene3d->getActiveCamera();
  if (!cam)
    return {{}, {}};

  float w = static_cast<float>(scene3d->getViewportWidth());
  float h = static_cast<float>(scene3d->getViewportHeight());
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
