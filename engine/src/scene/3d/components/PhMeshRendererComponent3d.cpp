#include "PhMeshRendererComponent3d.hpp"
#include "PhAABB.hpp"
#include "PhByteArray.hpp"
#include "PhComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhMesh3dResource.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include <cmath>
#include <cstddef>
#include <cstring>

struct ProjectorTransformBlock {
  float mvp[16];
  float model[16];
  float projectorViewProjection[16];
};
static_assert(sizeof(ProjectorTransformBlock) == 192,
              "ProjectorTransformBlock must be 192 bytes");

struct ProjectorDepthTransformBlock {
  float mvp[16];
};
static_assert(sizeof(ProjectorDepthTransformBlock) == 64,
              "ProjectorDepthTransformBlock must be 64 bytes");

struct ProjectorBlock {
  float color[4];
  float params[4];
  float position[4];
  float occlusion[4];
};
static_assert(sizeof(ProjectorBlock) == 64, "ProjectorBlock must be 64 bytes");

namespace {

// Möller–Trumbore over the mesh in its own local space. Returns the nearest
// positive hit distance along (origin, dir), or -1 if the ray misses. `dir` is
// the local (un-normalized) ray direction, so the returned t matches the world
// ray's t and stays comparable across nodes.
float raycastMeshLocal(const PhMesh3dResource &mesh, const PhVector3f &origin,
                       const PhVector3f &dir) {
  const uint8_t *vbytes = mesh.getVertexData().data();
  const uint8_t *ibytes = mesh.getIndexData().data();
  if (!vbytes || !ibytes)
    return -1.0f;

  const size_t vstride = sizeof(PhMesh3dResource::Vertex);
  const uint32_t vcount = mesh.getVertexCount();
  const uint32_t icount = mesh.getIndexCount();
  const uint32_t *indices = reinterpret_cast<const uint32_t *>(ibytes);
  auto pos = [&](uint32_t idx) -> PhVector3f {
    return reinterpret_cast<const PhMesh3dResource::Vertex *>(vbytes +
                                                              idx * vstride)
        ->position;
  };

  constexpr float eps = 1e-7f;
  float best = -1.0f;
  auto testTri = [&](uint32_t i0, uint32_t i1, uint32_t i2) {
    if (i0 >= vcount || i1 >= vcount || i2 >= vcount)
      return;
    const PhVector3f v0 = pos(i0);
    const PhVector3f e1 = pos(i1) - v0;
    const PhVector3f e2 = pos(i2) - v0;
    const PhVector3f p = dir.cross(e2);
    const float det = e1.dot(p);
    if (std::abs(det) < eps)
      return;
    const float inv = 1.0f / det;
    const PhVector3f tv = origin - v0;
    const float u = tv.dot(p) * inv;
    if (u < 0.0f || u > 1.0f)
      return;
    const PhVector3f q = tv.cross(e1);
    const float v = dir.dot(q) * inv;
    if (v < 0.0f || u + v > 1.0f)
      return;
    const float t = e2.dot(q) * inv;
    if (t > eps && (best < 0.0f || t < best))
      best = t;
  };

  // Sub-mesh index ranges are relative to each sub-mesh's vertexOffset (the GPU
  // adds it at draw time), so mirror that here. No sub-meshes => flat range.
  const auto &subs = mesh.getSubMeshes();
  if (subs.empty()) {
    for (uint32_t i = 0; i + 2 < icount; i += 3)
      testTri(indices[i], indices[i + 1], indices[i + 2]);
  } else {
    for (const auto &s : subs) {
      const uint32_t off = static_cast<uint32_t>(s.vertexOffset);
      for (uint32_t k = 0; k + 2 < s.indexCount; k += 3) {
        const uint32_t base = s.firstIndex + k;
        if (base + 2 >= icount)
          break;
        testTri(off + indices[base], off + indices[base + 1],
                off + indices[base + 2]);
      }
    }
  }
  return best;
}

struct ProjectorPipelineCache {
  std::unique_ptr<PhGpuShader> shader;
  std::shared_ptr<PhGpuPipeline> pipeline;
  std::unique_ptr<PhGpuShader> depthShader;
  std::shared_ptr<PhGpuPipeline> depthPipeline;
};

ProjectorPipelineCache &projectorPipelineCache() {
  static ProjectorPipelineCache cache;
  return cache;
}

bool ensureProjectorPipeline() {
  auto &cache = projectorPipelineCache();
  if (cache.pipeline && cache.pipeline->isValid())
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/projector.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile("exe://shader/projector.frag.spv"))
    return false;

  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(2);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid())
    return false;

  auto pipeline = device->newPipeline();
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;

  PhGpuVertexBinding vb;
  vb.binding = 0;
  vb.stride = sizeof(PhMesh3dResource::Vertex);
  vb.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vb);

  auto addAttr = [&](uint32_t loc, PhGpuVertexFormat fmt, uint32_t off) {
    PhGpuVertexAttribute a;
    a.location = loc;
    a.binding = 0;
    a.format = fmt;
    a.offset = off;
    desc.vertexAttributes.push_back(a);
  };
  addAttr(0, PhGpuVertexFormat::Float3,
          offsetof(PhMesh3dResource::Vertex, position));
  addAttr(1, PhGpuVertexFormat::Float3,
          offsetof(PhMesh3dResource::Vertex, normal));
  addAttr(2, PhGpuVertexFormat::Float4,
          offsetof(PhMesh3dResource::Vertex, color));
  addAttr(3, PhGpuVertexFormat::Float2,
          offsetof(PhMesh3dResource::Vertex, texCoord));

  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
  desc.sampleCount = gs->getMsaaSampleCount();
  desc.depthTestEnable = true;
  desc.depthWriteEnable = false;
  desc.depthCompareOp = PhGpuCompareOp::LessOrEqual;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  desc.blendEnable = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;

  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return false;

  cache.shader = std::move(shader);
  cache.pipeline = std::move(pipeline);
  return true;
}

bool ensureProjectorDepthPipeline() {
  auto &cache = projectorPipelineCache();
  if (cache.depthPipeline && cache.depthPipeline->isValid())
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile(
          "exe://shader/projector_depth.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          "exe://shader/projector_depth.frag.spv"))
    return false;

  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(0);
  shader->setFragmentUniformBufferCount(0);
  if (!shader->create() || !shader->isValid())
    return false;

  auto pipeline = device->newPipeline();
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentCount = 1;
  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::R8);
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = true;
  desc.depthCompareOp = PhGpuCompareOp::Less;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

  PhGpuVertexBinding vb;
  vb.binding = 0;
  vb.stride = sizeof(PhMesh3dResource::Vertex);
  vb.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vb);

  PhGpuVertexAttribute position;
  position.location = 0;
  position.binding = 0;
  position.format = PhGpuVertexFormat::Float3;
  position.offset = offsetof(PhMesh3dResource::Vertex, position);
  desc.vertexAttributes.push_back(position);

  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return false;

  cache.depthShader = std::move(shader);
  cache.depthPipeline = std::move(pipeline);
  return true;
}

void bindProjectorPass(PhGpuCommandBuffer &commandBuffer,
                       const PhMaterialRenderContext &materialContext,
                       const PhProjectorRenderData &projector) {
  auto &cache = projectorPipelineCache();
  commandBuffer.bindGraphicsPipeline(*cache.pipeline);

  ProjectorTransformBlock tb{};
  std::memcpy(tb.mvp, materialContext.mvp.data(), sizeof(tb.mvp));
  std::memcpy(tb.model, materialContext.modelMatrix.data(), sizeof(tb.model));
  std::memcpy(tb.projectorViewProjection, projector.viewProjection.data(),
              sizeof(tb.projectorViewProjection));
  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));
  commandBuffer.pushVertexUniformData(0, tbData);

  ProjectorBlock pb{};
  pb.color[0] = projector.color.r;
  pb.color[1] = projector.color.g;
  pb.color[2] = projector.color.b;
  pb.color[3] = projector.color.a;
  pb.params[0] = projector.intensity;
  pb.params[1] = projector.opacity;
  pb.params[2] = projector.angleFadeStart;
  pb.params[3] = projector.angleFadeEnd;
  pb.position[0] = projector.position.x();
  pb.position[1] = projector.position.y();
  pb.position[2] = projector.position.z();
  pb.position[3] = 1.0f;
  pb.occlusion[0] = projector.occlusionBias;
  PhByteArray pbData(reinterpret_cast<const uint8_t *>(&pb), sizeof(pb));
  commandBuffer.pushFragmentUniformData(0, pbData);
  commandBuffer.bindFragmentSampler(0, *projector.texture, *projector.sampler);
  commandBuffer.bindFragmentSampler(1, *projector.occlusionDepthTexture,
                                    *projector.occlusionDepthSampler);
}

} // namespace

struct PhMeshRendererComponent3d::Impl {
  PhResourceRef<PhMesh3dResource> mesh;
  std::vector<PhResourceRef<PhMaterial3dResource>> materials;
  bool active = false;

  bool castShadows = true;
  bool receiveShadows = true;
  bool receiveProjectors = true;
};

PhMeshRendererComponent3d::PhMeshRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhMeshRendererComponent3d::~PhMeshRendererComponent3d() = default;

void PhMeshRendererComponent3d::setMesh(PhSharedRef<PhMesh3dResource> mesh) {
  if (_impl->mesh.get() == mesh.get()) {
    return;
  }
  _impl->mesh.set(mesh.shared());
  if (_impl->active)
    _impl->mesh.setActive(true);
  notifyPropertyChanged("mesh");
}

PhSharedRef<PhMesh3dResource> PhMeshRendererComponent3d::getMesh() const {
  return _impl->mesh.shared();
}

void PhMeshRendererComponent3d::setMaterials(
    std::vector<std::shared_ptr<PhMaterial3dResource>> materials) {
  _impl->materials.clear();
  _impl->materials.reserve(materials.size());
  for (auto &m : materials) {
    PhResourceRef<PhMaterial3dResource> slot(std::move(m));
    slot.setActive(_impl->active);
    _impl->materials.push_back(std::move(slot));
  }
  notifyPropertyChanged("materials");
}

std::vector<std::shared_ptr<PhMaterial3dResource>>
PhMeshRendererComponent3d::getMaterials() const {
  std::vector<std::shared_ptr<PhMaterial3dResource>> out;
  out.reserve(_impl->materials.size());
  for (const auto &m : _impl->materials)
    out.push_back(m.shared());
  return out;
}

void PhMeshRendererComponent3d::setMaterialAt(
    uint32_t slotIndex, std::shared_ptr<PhMaterial3dResource> material) {
  if (slotIndex >= _impl->materials.size()) {
    _impl->materials.resize(slotIndex + 1);
  }
  _impl->materials[slotIndex].set(std::move(material));
  _impl->materials[slotIndex].setActive(_impl->active);
  notifyPropertyChanged("materials");
}

std::shared_ptr<PhMaterial3dResource>
PhMeshRendererComponent3d::getMaterialAt(uint32_t slotIndex) const {
  if (slotIndex >= _impl->materials.size()) {
    return nullptr;
  }
  return _impl->materials[slotIndex].shared();
}

void PhMeshRendererComponent3d::render3d(const PhRender3dContext &context) {
  if (!_impl->mesh) {
    return;
  }

  PhGpuCommandBuffer &commandBuffer = context.commandBuffer;

  PhMatrix4f modelMatrix =
      getNode() ? getNode()->getWorldMatrix() : PhMatrix4f::Identity();

  PhMaterialRenderContext ctx;
  ctx.mvp = context.viewProjection * modelMatrix;
  ctx.modelMatrix = modelMatrix;
  ctx.cameraPosition = context.cameraPosition;

  auto *vb = _impl->mesh->getVertexBuffer();
  auto *ib = _impl->mesh->getIndexBuffer();
  if (!vb || !ib) {
    return;
  }

  commandBuffer.bindVertexBuffer(0, *vb, 0);
  commandBuffer.bindIndexBuffer(*ib, 0, false);

  const auto &subMeshes = _impl->mesh->getSubMeshes();
  if (subMeshes.empty()) {
    // One submesh-less mesh: each material slot is a render layer drawn over
    // the whole mesh (Unity-style). With a single material this is one draw;
    // extra slots add overlay passes (e.g. base + outline) in slot order.
    for (auto &slot : _impl->materials) {
      auto *mat = slot.get();
      // Skip the draw when the pipeline is not ready, else SDL_GPU asserts on
      // an indexed draw with no pipeline bound.
      if (!mat || !mat->bind(commandBuffer, ctx)) {
        continue;
      }
      commandBuffer.drawIndexed(_impl->mesh->getIndexCount(), 1, 0, 0, 0);
    }
  } else {
    for (const auto &sub : subMeshes) {
      uint32_t slotIdx = sub.materialSlotIndex;
      auto *mat = (slotIdx < _impl->materials.size())
                      ? _impl->materials[slotIdx].get()
                      : nullptr;
      if (!mat) {
        continue;
      }
      if (!mat->bind(commandBuffer, ctx)) {
        continue;
      }
      commandBuffer.drawIndexed(sub.indexCount, 1, sub.firstIndex,
                                sub.vertexOffset, 0);
    }
  }

  if (!_impl->receiveProjectors || !context.projectors ||
      context.projectors->empty() || !ensureProjectorPipeline())
    return;

  for (const auto &projector : *context.projectors) {
    if (!projector.texture || !projector.sampler)
      continue;
    bindProjectorPass(commandBuffer, ctx, projector);
    if (subMeshes.empty()) {
      commandBuffer.drawIndexed(_impl->mesh->getIndexCount(), 1, 0, 0, 0);
    } else {
      for (const auto &sub : subMeshes)
        commandBuffer.drawIndexed(sub.indexCount, 1, sub.firstIndex,
                                  sub.vertexOffset, 0);
    }
  }
}

void PhMeshRendererComponent3d::renderDepth3d(
    const PhDepthRender3dContext &context) {
  if (!_impl->mesh || !ensureProjectorDepthPipeline()) {
    return;
  }

  auto *vb = _impl->mesh->getVertexBuffer();
  auto *ib = _impl->mesh->getIndexBuffer();
  if (!vb || !ib) {
    return;
  }

  const PhMatrix4f modelMatrix =
      getNode() ? getNode()->getWorldMatrix() : PhMatrix4f::Identity();
  ProjectorDepthTransformBlock tb{};
  const PhMatrix4f mvp = context.viewProjection * modelMatrix;
  std::memcpy(tb.mvp, mvp.data(), sizeof(tb.mvp));
  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));

  auto &cache = projectorPipelineCache();
  auto &commandBuffer = context.commandBuffer;
  commandBuffer.bindGraphicsPipeline(*cache.depthPipeline);
  commandBuffer.pushVertexUniformData(0, tbData);
  commandBuffer.bindVertexBuffer(0, *vb, 0);
  commandBuffer.bindIndexBuffer(*ib, 0, false);

  const auto &subMeshes = _impl->mesh->getSubMeshes();
  if (subMeshes.empty()) {
    commandBuffer.drawIndexed(_impl->mesh->getIndexCount(), 1, 0, 0, 0);
  } else {
    for (const auto &sub : subMeshes)
      commandBuffer.drawIndexed(sub.indexCount, 1, sub.firstIndex,
                                sub.vertexOffset, 0);
  }
}

float PhMeshRendererComponent3d::pick(const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !getNode())
    return -1.0f;
  PhMesh3dResource *mesh = _impl->mesh.get();
  if (!mesh)
    return -1.0f;
  const PhAABB &bounds = mesh->getLocalBounds();
  if (!bounds.isValid())
    return -1.0f;

  // Transform the ray into the node's local space once (cheaper than per
  // triangle). Direction stays un-normalized so t is preserved across the
  // transform and stays comparable with other components' world-space t.
  const PhMatrix4f invWorld = getNode()->getWorldMatrix().inverse();
  auto toLocal = [&](const PhVector3f &v, float wc) -> PhVector3f {
    auto r = invWorld * PhVector4f(v.x(), v.y(), v.z(), wc);
    return PhVector3f(r(0), r(1), r(2));
  };
  const PhVector3f lo = toLocal(context.rayOrigin, 1.0f);
  const PhVector3f ld = toLocal(context.rayDirection, 0.0f);

  float tAabb;
  if (!bounds.intersectRay(lo, ld, tAabb))
    return -1.0f;
  return raycastMeshLocal(*mesh, lo, ld);
}

void PhMeshRendererComponent3d::setCastShadows(bool castShadows) {
  if (_impl->castShadows == castShadows) {
    return;
  }
  _impl->castShadows = castShadows;
  notifyPropertyChanged("castShadows");
}

bool PhMeshRendererComponent3d::getCastShadows() const {
  return _impl->castShadows;
}

void PhMeshRendererComponent3d::setReceiveShadows(bool receiveShadows) {
  if (_impl->receiveShadows == receiveShadows) {
    return;
  }
  _impl->receiveShadows = receiveShadows;
  notifyPropertyChanged("receiveShadows");
}

bool PhMeshRendererComponent3d::getReceiveShadows() const {
  return _impl->receiveShadows;
}

void PhMeshRendererComponent3d::setReceiveProjectors(bool receiveProjectors) {
  if (_impl->receiveProjectors == receiveProjectors) {
    return;
  }
  _impl->receiveProjectors = receiveProjectors;
  notifyPropertyChanged("receiveProjectors");
}

bool PhMeshRendererComponent3d::getReceiveProjectors() const {
  return _impl->receiveProjectors;
}

PH_REGISTRATION {
  PhType<PhMeshRendererComponent3d>("PhMeshRendererComponent3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta("nodePreset", "Mesh")
      .type_meta("presetCategory", "Geometry")
      .property(
          "castShadows",
          [](const PhMeshRendererComponent3d &m) { return m.getCastShadows(); },
          [](PhMeshRendererComponent3d &m, bool v) { m.setCastShadows(v); })
      .property(
          "receiveShadows",
          [](const PhMeshRendererComponent3d &m) {
            return m.getReceiveShadows();
          },
          [](PhMeshRendererComponent3d &m, bool v) { m.setReceiveShadows(v); })
      .property(
          "receiveProjectors",
          [](const PhMeshRendererComponent3d &m) {
            return m.getReceiveProjectors();
          },
          [](PhMeshRendererComponent3d &m, bool v) {
            m.setReceiveProjectors(v);
          })
      // Mesh + materials are stored as resource references (ids), resolved on
      // load. Imported model parts are published into the ResourceServer with
      // stable ids, so these edit as ordinary object references in the
      // inspector (single ref + ref list).
      .property("mesh", &PhMeshRendererComponent3d::getMesh,
                &PhMeshRendererComponent3d::setMesh)
      .property("materials", &PhMeshRendererComponent3d::getMaterials,
                &PhMeshRendererComponent3d::setMaterials)
      .property_meta("refElement", "PhMaterial3dResource");
}

void PhMeshRendererComponent3d::onLoad() {
  // Mesh + material references are resolved by the scene archive before load;
  // activating the holders brings them (and their textures) online while
  // loaded.
  _impl->active = true;
  _impl->mesh.setActive(true);
  for (auto &m : _impl->materials)
    m.setActive(true);
}

void PhMeshRendererComponent3d::onUnload() {
  _impl->active = false;
  _impl->mesh.setActive(false);
  for (auto &m : _impl->materials)
    m.setActive(false);
}

void PhMeshRendererComponent3d::onStart() {}

void PhMeshRendererComponent3d::onStop() {}
