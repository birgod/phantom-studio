#include "PhEditorOverlayRenderer.hpp"
#include "PhByteArray.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuShader.hpp"
#include "PhGraphicsServer.hpp"
#include "PhLightComponent3d.hpp"
#include "PhLogger.hpp"
#include "PhNode3d.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <vector>

static constexpr int TUBE_SEGS = 4;
static constexpr int CIRCLE_SEGS = 16;
static constexpr float SCALE_FACTOR = 0.10f;
static constexpr float TUBE_RADIUS_RATIO = 0.025f;
static constexpr float FRUSTUM_DISPLAY_FAR = 5.0f;

static const float CAM_COLOR[4] = {1.0f, 1.0f, 1.0f, 1.0f};
static const float LIGHT_COLOR[4] = {1.0f, 0.85f, 0.2f, 1.0f};
static const float SPOT_COLOR[4] = {1.0f, 0.55f, 0.1f, 1.0f};

struct OverlayVertex {
  float x, y, z;
};
static_assert(sizeof(OverlayVertex) == 12);

struct VertUniform {
  float mvp[16];
};
static_assert(sizeof(VertUniform) == 64);

struct FragUniform {
  float color[4];
};
static_assert(sizeof(FragUniform) == 16);

// ---------- geometry helpers ----------

static void buildPerpBasis(const PhVector3f &d, PhVector3f &u, PhVector3f &v) {
  PhVector3f ref(0.0f, 1.0f, 0.0f);
  if (std::abs(d.dot(ref)) > 0.9f)
    ref = PhVector3f(1.0f, 0.0f, 0.0f);
  u = d.cross(ref).normalized();
  v = d.cross(u).normalized();
}

static void appendTube(const PhVector3f &p0, const PhVector3f &p1,
                       float radius, std::vector<OverlayVertex> &verts,
                       std::vector<uint16_t> &indices) {
  PhVector3f d = p1 - p0;
  if (d.norm() < 1e-6f)
    return;
  d.normalize();
  PhVector3f u, v;
  buildPerpBasis(d, u, v);

  const auto base = static_cast<uint16_t>(verts.size());
  for (int i = 0; i < TUBE_SEGS; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / TUBE_SEGS;
    PhVector3f off = u * (std::cos(a) * radius) + v * (std::sin(a) * radius);
    PhVector3f q0 = p0 + off, q1 = p1 + off;
    verts.push_back({q0.x(), q0.y(), q0.z()});
    verts.push_back({q1.x(), q1.y(), q1.z()});
  }
  for (int i = 0; i < TUBE_SEGS; i++) {
    int next = (i + 1) % TUBE_SEGS;
    uint16_t a0 = base + static_cast<uint16_t>(i * 2);
    uint16_t a1 = base + static_cast<uint16_t>(i * 2 + 1);
    uint16_t b0 = base + static_cast<uint16_t>(next * 2);
    uint16_t b1 = base + static_cast<uint16_t>(next * 2 + 1);
    indices.insert(indices.end(), {a0, a1, b0, a1, b1, b0});
  }
}

static void appendCircle(const PhVector3f &center, const PhVector3f &ax0,
                         const PhVector3f &ax1, float radius, float tubeRadius,
                         std::vector<OverlayVertex> &verts,
                         std::vector<uint16_t> &indices) {
  PhVector3f prev;
  for (int i = 0; i <= CIRCLE_SEGS; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / CIRCLE_SEGS;
    PhVector3f pt =
        center + ax0 * (std::cos(a) * radius) + ax1 * (std::sin(a) * radius);
    if (i > 0)
      appendTube(prev, pt, tubeRadius, verts, indices);
    prev = pt;
  }
}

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

static void buildCameraOverlay(PhCameraComponent3d *cam, float tubeRadius,
                               std::vector<OverlayVertex> &verts,
                               std::vector<uint16_t> &indices) {
  if (!cam->getNode())
    return;
  const PhMatrix4f &world = cam->getNode()->getWorldMatrix();

  float fovRad = cam->getFieldOfView() * (std::numbers::pi_v<float> / 180.0f);
  float tanH = std::tan(fovRad * 0.5f);
  float ar = cam->getAspectRatio();
  float dFar = std::min(cam->getFarPlane(), FRUSTUM_DISPLAY_FAR);
  float hw = dFar * tanH * ar;
  float hh = dFar * tanH;

  // Camera looks along +Z in local space.
  // Lines radiate from the focal origin to the four far corners.
  PhVector3f origin = xformPt(world, {0, 0, 0});
  PhVector3f p[4];
  p[0] = xformPt(world, {-hw,  hh, dFar}); // TL
  p[1] = xformPt(world, { hw,  hh, dFar}); // TR
  p[2] = xformPt(world, { hw, -hh, dFar}); // BR
  p[3] = xformPt(world, {-hw, -hh, dFar}); // BL

  for (int i = 0; i < 4; i++)
    appendTube(origin, p[i], tubeRadius, verts, indices);
  for (int i = 0; i < 4; i++)
    appendTube(p[i], p[(i + 1) % 4], tubeRadius, verts, indices);

  // Small triangle pointer at top-center of far rect (camera up indicator)
  PhVector3f tc = (p[0] + p[1]) * 0.5f;
  PhVector3f right = worldAxis(world, 0);
  PhVector3f up = worldAxis(world, 1);
  float ts = hh * 0.12f; // Small fixed proportion of frustum height

  auto tb = static_cast<uint16_t>(verts.size());
  PhVector3f tA = tc + right * ts;
  PhVector3f tB = tc + up * (ts * 1.2f);
  PhVector3f tC = tc - right * ts;
  verts.push_back({tA.x(), tA.y(), tA.z()});
  verts.push_back({tB.x(), tB.y(), tB.z()});
  verts.push_back({tC.x(), tC.y(), tC.z()});
  indices.insert(indices.end(),
                 {tb, static_cast<uint16_t>(tb + 1),
                  static_cast<uint16_t>(tb + 2)});
}

static void buildDirectionalLightOverlay(const PhMatrix4f &world, float scale,
                                         float tubeRadius,
                                         std::vector<OverlayVertex> &verts,
                                         std::vector<uint16_t> &indices) {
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
    appendTube(origin + off, origin + off + fwd * arrowLen, tubeRadius, verts,
               indices);

  // Small cross at center arrowhead
  PhVector3f tip = origin + fwd * arrowLen;
  float cs = tubeRadius * 5.0f;
  appendTube(tip - right * cs, tip + right * cs, tubeRadius * 0.8f, verts,
             indices);
  appendTube(tip - up * cs, tip + up * cs, tubeRadius * 0.8f, verts, indices);
}

static void buildPointLightOverlay(const PhMatrix4f &world, float range,
                                   float tubeRadius,
                                   std::vector<OverlayVertex> &verts,
                                   std::vector<uint16_t> &indices) {
  PhVector3f center = worldPos(world);
  PhVector3f ax0 = worldAxis(world, 0);
  PhVector3f ax1 = worldAxis(world, 1);
  PhVector3f ax2 = worldAxis(world, 2);

  appendCircle(center, ax0, ax1, range, tubeRadius, verts, indices);
  appendCircle(center, ax0, ax2, range, tubeRadius, verts, indices);
  appendCircle(center, ax1, ax2, range, tubeRadius, verts, indices);
}

static void buildSpotLightOverlay(const PhMatrix4f &world, float range,
                                  float spotAngle, float tubeRadius,
                                  std::vector<OverlayVertex> &verts,
                                  std::vector<uint16_t> &indices) {
  PhVector3f origin = worldPos(world);
  PhVector3f fwd = worldAxis(world, 2);
  PhVector3f right = worldAxis(world, 0);
  PhVector3f up = worldAxis(world, 1);

  float halfRad = spotAngle * (std::numbers::pi_v<float> / 180.0f);
  float coneRadius = range * std::tan(halfRad);
  PhVector3f coneCenter = origin + fwd * range;

  appendTube(origin, coneCenter, tubeRadius, verts, indices);
  for (int i = 0; i < 8; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / 8;
    PhVector3f rim = coneCenter + right * (std::cos(a) * coneRadius) +
                     up * (std::sin(a) * coneRadius);
    appendTube(origin, rim, tubeRadius, verts, indices);
  }
  appendCircle(coneCenter, right, up, coneRadius, tubeRadius, verts, indices);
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

struct GpuBatch {
  std::unique_ptr<PhGpuBuffer> vb;
  std::unique_ptr<PhGpuBuffer> ib;
};

static bool uploadBatch(GpuBatch &batch, PhGpuDevice *device,
                        const std::vector<OverlayVertex> &verts,
                        const std::vector<uint16_t> &indices) {
  if (verts.empty() || indices.empty())
    return false;

  uint32_t vbBytes = static_cast<uint32_t>(verts.size() * sizeof(OverlayVertex));
  uint32_t ibBytes = static_cast<uint32_t>(indices.size() * sizeof(uint16_t));

  if (!batch.vb || batch.vb->size() < vbBytes) {
    batch.vb = device->newBuffer();
    batch.vb->setType(PhGpuBufferType::Vertex);
    batch.vb->setUsage(PhGpuBufferUsage::Stream);
    batch.vb->setSize(vbBytes * 2);
    if (!batch.vb->create()) {
      batch.vb.reset();
      return false;
    }
  }
  if (!batch.ib || batch.ib->size() < ibBytes) {
    batch.ib = device->newBuffer();
    batch.ib->setType(PhGpuBufferType::Index);
    batch.ib->setUsage(PhGpuBufferUsage::Stream);
    batch.ib->setSize(ibBytes * 2);
    if (!batch.ib->create()) {
      batch.ib.reset();
      return false;
    }
  }
  batch.vb->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(verts.data()), vbBytes));
  batch.ib->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()), ibBytes));
  return true;
}

struct PhEditorOverlayRenderer::Impl {
  std::unique_ptr<PhGpuShader> gpuShader;
  std::shared_ptr<PhGpuPipeline> pipeline;

  GpuBatch camBatch;
  GpuBatch lightBatch; // non-spot verts first, then spot verts; separate index ranges
};

PhEditorOverlayRenderer::PhEditorOverlayRenderer()
    : _impl(std::make_unique<Impl>()) {}
PhEditorOverlayRenderer::~PhEditorOverlayRenderer() = default;

bool PhEditorOverlayRenderer::ensurePipeline() {
  if (_impl->pipeline)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexSpirvFromFile("exe://shader/gizmo.vert.spv") ||
      !shader->loadFragmentSpirvFromFile("exe://shader/gizmo.frag.spv")) {
    PH_LOG_ERROR("PhEditorOverlayRenderer: failed to load shaders");
    return false;
  }
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(0);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid()) {
    PH_LOG_ERROR("PhEditorOverlayRenderer: shader create failed");
    return false;
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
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
    PH_LOG_ERROR("PhEditorOverlayRenderer: pipeline create failed");
    return false;
  }

  _impl->gpuShader = std::move(shader);
  _impl->pipeline = std::move(pipeline);
  return true;
}

void PhEditorOverlayRenderer::render(PhGpuCommandBuffer &cb,
                                     const PhMatrix4f &viewProjection,
                                     const PhVector3f &camPos,
                                     PhNode3d *root,
                                     const PhCameraComponent3d *activeCamera) {
  if (!root || !ensurePipeline())
    return;

  std::vector<PhCameraComponent3d *> cameras;
  std::vector<PhLightComponent3d *> lights;
  collectComponents(root, cameras, lights);

  // Skip the active (rendering) camera — its frustum is viewed from inside.
  cameras.erase(
      std::remove(cameras.begin(), cameras.end(), activeCamera),
      cameras.end());

  if (cameras.empty() && lights.empty())
    return;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice())
    return;
  auto *device = gs->getDevice();

  // ---- Camera batch ----
  std::vector<OverlayVertex> camV;
  std::vector<uint16_t> camI;
  for (auto *cam : cameras) {
    if (!cam->getNode())
      continue;
    PhVector3f np = worldPos(cam->getNode()->getWorldMatrix());
    float scale = std::max((camPos - np).norm() * SCALE_FACTOR, 0.1f);
    buildCameraOverlay(cam, scale * TUBE_RADIUS_RATIO, camV, camI);
  }

  // ---- Light batch (non-spot and spot merged, using vertexOffset) ----
  // Layout: verts = [nonSpotVerts..., spotVerts...]
  //         indices = [nonSpotIndices(base-0)..., spotIndices(base-0)...]
  std::vector<OverlayVertex> nonSpotV, spotV;
  std::vector<uint16_t> nonSpotI, spotI;
  using LT = PhLightComponent3d::LightType;
  for (auto *light : lights) {
    if (!light->getNode())
      continue;
    const PhMatrix4f &world = light->getNode()->getWorldMatrix();
    PhVector3f np = worldPos(world);
    float scale = std::max((camPos - np).norm() * SCALE_FACTOR, 0.1f);
    float tr = scale * TUBE_RADIUS_RATIO;
    if (light->getLightType() == LT::Spot) {
      buildSpotLightOverlay(world, light->getRange(), light->getSpotAngle(),
                            tr, spotV, spotI);
    } else if (light->getLightType() == LT::Directional) {
      buildDirectionalLightOverlay(world, scale, tr, nonSpotV, nonSpotI);
    } else {
      buildPointLightOverlay(world, light->getRange(), tr, nonSpotV, nonSpotI);
    }
  }

  // Merge non-spot + spot into one light batch buffer
  std::vector<OverlayVertex> lightV;
  std::vector<uint16_t> lightI;
  lightV.insert(lightV.end(), nonSpotV.begin(), nonSpotV.end());
  lightV.insert(lightV.end(), spotV.begin(), spotV.end());
  lightI.insert(lightI.end(), nonSpotI.begin(), nonSpotI.end());
  lightI.insert(lightI.end(), spotI.begin(), spotI.end());

  // ---- Upload ----
  const bool hasCam = uploadBatch(_impl->camBatch, device, camV, camI);
  const bool hasLight = uploadBatch(_impl->lightBatch, device, lightV, lightI);

  if (!hasCam && !hasLight)
    return;

  // ---- Draw ----
  cb.bindGraphicsPipeline(*_impl->pipeline);

  VertUniform vu{};
  std::memcpy(vu.mvp, viewProjection.data(), sizeof(float) * 16);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&vu), sizeof(vu)));

  FragUniform fu{};

  if (hasCam) {
    cb.bindVertexBuffer(0, *_impl->camBatch.vb);
    cb.bindIndexBuffer(*_impl->camBatch.ib, 0, true);
    std::memcpy(fu.color, CAM_COLOR, sizeof(float) * 4);
    cb.pushFragmentUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&fu), sizeof(fu)));
    cb.drawIndexed(static_cast<uint32_t>(camI.size()));
  }

  if (hasLight) {
    cb.bindVertexBuffer(0, *_impl->lightBatch.vb);
    cb.bindIndexBuffer(*_impl->lightBatch.ib, 0, true);

    uint32_t nsICount = static_cast<uint32_t>(nonSpotI.size());
    uint32_t nsVCount = static_cast<uint32_t>(nonSpotV.size());
    uint32_t spICount = static_cast<uint32_t>(spotI.size());

    if (nsICount > 0) {
      std::memcpy(fu.color, LIGHT_COLOR, sizeof(float) * 4);
      cb.pushFragmentUniformData(
          0, PhByteArray(reinterpret_cast<const uint8_t *>(&fu), sizeof(fu)));
      cb.drawIndexed(nsICount, 1, 0, 0);
    }
    if (spICount > 0) {
      std::memcpy(fu.color, SPOT_COLOR, sizeof(float) * 4);
      cb.pushFragmentUniformData(
          0, PhByteArray(reinterpret_cast<const uint8_t *>(&fu), sizeof(fu)));
      cb.drawIndexed(spICount, 1, nsICount,
                     static_cast<int32_t>(nsVCount));
    }
  }
}

void PhEditorOverlayRenderer::invalidate() {
  _impl->pipeline.reset();
  _impl->gpuShader.reset();
  _impl->camBatch.vb.reset();
  _impl->camBatch.ib.reset();
  _impl->lightBatch.vb.reset();
  _impl->lightBatch.ib.reset();
}
