#include "scene/3d/components/PhMeshRendererComponent3d.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhHash.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPostProcessChain.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

// Projectors are shaded in one pass over a batch of up to MAX_PROJECTORS,
// rather than one additive draw each. Must match MAX_PROJECTORS in
// projector.vert.hlsl / projector.frag.hlsl.
static constexpr size_t MAX_PROJECTORS = 4;

struct ProjectorTransformBlock {
  float mvp[16];
  float model[16];
  float projectorViewProjection[MAX_PROJECTORS][16];
};
static_assert(sizeof(ProjectorTransformBlock) == 384,
              "ProjectorTransformBlock must be 384 bytes");

struct ProjectorDepthTransformBlock {
  float mvp[16];
};
static_assert(sizeof(ProjectorDepthTransformBlock) == 64,
              "ProjectorDepthTransformBlock must be 64 bytes");

struct ProjectorSlot {
  float color[4];
  float params[4];
  float position[4];
  // x = bias, yzw = this projector's first tile in the shared shadow atlas.
  float occlusion[4];
  // x = shape (0 frustum, 1 panoramic), y = layout, z = range,
  // w = atlas tiles per side
  float shape[4];
  float bendFrame[4];
  float bendPixel[4];
  float bendRadial[4];
  float bendRational[4];
};
static_assert(sizeof(ProjectorSlot) == 144, "ProjectorSlot must be 144 bytes");

struct ProjectorBlock {
  ProjectorSlot projectors[MAX_PROJECTORS];
  // x = how many slots are in use, y = how the batch folds (PhProjector's
  // BlendMode). Every projector in a batch shares the mode, since one draw has
  // one blend state.
  int32_t projectorCount[4];
};
static_assert(sizeof(ProjectorBlock) == 592,
              "ProjectorBlock must be 592 bytes");

// Normal, Additive, Multiply -- mirrors PhProjectorComponent3d::BlendMode.
constexpr size_t BLEND_MODE_COUNT = 3;
// Count1 to Count8 -- PhGpuSampleCount's values index it.
constexpr size_t SAMPLE_COUNT_COUNT = 4;

namespace {

struct ProjectorPipelineCache {
  std::unique_ptr<PhGpuShader> shader;
  // One per blend mode: the fold happens in the shader, but how the result
  // meets what is already on the surface is blend state, which belongs to the
  // pipeline. And one per sample count of the pass it draws in.
  std::shared_ptr<PhGpuPipeline> pipeline[SAMPLE_COUNT_COUNT][BLEND_MODE_COUNT];
  // Solid, and cut out by a texture's alpha.
  std::unique_ptr<PhGpuShader> depthShader[2];
  std::shared_ptr<PhGpuPipeline> depthPipeline[2];
  // The server whose teardown this cache is hooked into. Null once that server
  // has torn down, so a later one re-registers.
  PhGpuServer *teardownServer = nullptr;
};

ProjectorPipelineCache &projectorPipelineCache() {
  static ProjectorPipelineCache cache;
  return cache;
}

// The cache is shared by every mesh renderer and outlives the GPU server, so
// its pipelines must be dropped before the device they belong to is destroyed.
void ensureTeardownRegistered(PhGpuServer &server) {
  auto &cache = projectorPipelineCache();
  if (cache.teardownServer == &server)
    return;

  cache.teardownServer = &server;
  server.addDeviceTeardownHandler([] {
    auto &cache = projectorPipelineCache();
    for (auto &perCount : cache.pipeline)
      for (auto &pipeline : perCount)
        pipeline.reset();
    cache.shader.reset();
    for (auto &pipeline : cache.depthPipeline)
      pipeline.reset();
    for (auto &shader : cache.depthShader)
      shader.reset();
    cache.teardownServer = nullptr;
  });
}

bool ensureProjectorPipeline(PhGpuSampleCount sampleCount) {
  auto &cache = projectorPipelineCache();
  auto &pipelines = cache.pipeline[static_cast<size_t>(sampleCount)];
  bool complete = true;
  for (const auto &pipeline : pipelines)
    complete = complete && pipeline && pipeline->isValid();
  if (complete)
    return true;

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();
  ensureTeardownRegistered(*gs);

  if (!cache.shader || !cache.shader->isValid()) {
    auto shader = device->newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/projector.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(
            "exe://shader/projector.frag.spv"))
      return false;

    shader->setVertexUniformBufferCount(1);
    // Per projector slot: the projected texture plus its occlusion depth map.
    // One image per projector, plus the one shadow atlas they all read their
    // occlusion out of.
    shader->setFragmentSamplerCount(MAX_PROJECTORS + 1);
    shader->setFragmentUniformBufferCount(1);
    if (!shader->create() || !shader->isValid())
      return false;
    cache.shader = std::move(shader);
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = cache.shader.get();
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

  desc.colorAttachmentFormats.push_back(PhPostProcessChain::HdrFormat);
  desc.sampleCount = sampleCount;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = false;
  desc.depthCompareOp = PhGpuCompareOp::LessOrEqual;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  desc.blendEnable = true;

  for (size_t mode = 0; mode < BLEND_MODE_COUNT; ++mode) {
    switch (mode) {
    case 1: // Additive: what the batch accumulated is simply added.
      desc.srcColorBlendFactor = PhGpuBlendFactor::One;
      desc.dstColorBlendFactor = PhGpuBlendFactor::One;
      desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
      desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
      break;
    case 2: // Multiply: the batch folds to a factor the surface is scaled by.
      desc.srcColorBlendFactor = PhGpuBlendFactor::DstColor;
      desc.dstColorBlendFactor = PhGpuBlendFactor::Zero;
      desc.srcAlphaBlendFactor = PhGpuBlendFactor::DstAlpha;
      desc.dstAlphaBlendFactor = PhGpuBlendFactor::Zero;
      break;
    default: // Normal: a premultiplied over, as derived in projector.frag.
      desc.srcColorBlendFactor = PhGpuBlendFactor::One;
      desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
      desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
      desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
      break;
    }
    auto pipeline = device->newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create())
      return false;
    pipelines[mode] = std::move(pipeline);
  }
  return true;
}

bool ensureProjectorDepthPipeline(bool cutout) {
  auto &cache = projectorPipelineCache();
  if (cache.depthPipeline[cutout] && cache.depthPipeline[cutout]->isValid())
    return true;

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();
  ensureTeardownRegistered(*gs);

  auto shader = device->newShader();
  const std::string name =
      cutout ? "projector_depth_cutout" : "projector_depth";
  if (!shader->loadVertexBytecodeFromFile("exe://shader/" + name +
                                          ".vert.spv") ||
      !shader->loadFragmentBytecodeFromFile("exe://shader/" + name +
                                            ".frag.spv"))
    return false;

  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(cutout ? 1 : 0);
  shader->setFragmentUniformBufferCount(cutout ? 1 : 0);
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
  if (cutout) {
    PhGpuVertexAttribute uv;
    uv.location = 1;
    uv.binding = 0;
    uv.format = PhGpuVertexFormat::Float2;
    uv.offset = offsetof(PhMesh3dResource::Vertex, texCoord);
    desc.vertexAttributes.push_back(uv);
  }

  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return false;

  cache.depthShader[cutout] = std::move(shader);
  cache.depthPipeline[cutout] = std::move(pipeline);
  return true;
}

void bindProjectorBatch(PhGpuCommandBuffer &commandBuffer,
                        const PhMaterialRenderContext &materialContext,
                        std::span<const PhProjectorRenderData *const> batch) {
  auto &cache = projectorPipelineCache();
  // Every projector in the batch shares a blend mode -- the caller split them
  // on it -- so the first one names the pipeline.
  const auto mode = static_cast<size_t>(std::clamp(
      batch.front()->blendMode, 0, static_cast<int>(BLEND_MODE_COUNT) - 1));
  commandBuffer.bindGraphicsPipeline(
      *cache.pipeline[static_cast<size_t>(materialContext.sampleCount)][mode]);

  ProjectorTransformBlock tb{};
  std::memcpy(tb.mvp, materialContext.mvp.data(), sizeof(tb.mvp));
  std::memcpy(tb.model, materialContext.modelMatrix.data(), sizeof(tb.model));

  ProjectorBlock pb{};
  pb.projectorCount[0] = static_cast<int32_t>(batch.size());
  pb.projectorCount[1] = static_cast<int32_t>(mode);

  for (size_t i = 0; i < batch.size(); ++i) {
    const PhProjectorRenderData &projector = *batch[i];
    std::memcpy(tb.projectorViewProjection[i], projector.viewProjection.data(),
                sizeof(tb.projectorViewProjection[i]));

    ProjectorSlot &slot = pb.projectors[i];
    slot.color[0] = projector.color.r;
    slot.color[1] = projector.color.g;
    slot.color[2] = projector.color.b;
    slot.color[3] = projector.color.a;
    slot.params[0] = projector.intensity;
    slot.params[1] = projector.opacity;
    slot.params[2] = projector.angleFadeStart;
    slot.params[3] = projector.angleFadeEnd;
    slot.position[0] = projector.position.x();
    slot.position[1] = projector.position.y();
    slot.position[2] = projector.position.z();
    slot.position[3] = 1.0f;
    slot.occlusion[0] = projector.occlusionBias;
    slot.occlusion[1] = projector.occlusionTile.x();
    slot.occlusion[2] = projector.occlusionTile.y();
    slot.occlusion[3] = projector.occlusionTile.z();
    slot.shape[0] = projector.panoramic ? 1.0f : 0.0f;
    slot.shape[1] = static_cast<float>(projector.layout);
    slot.shape[2] = projector.range;
    slot.shape[3] = projector.atlasTilesPerSide;
    if (projector.lensBend.bends) {
      std::memcpy(slot.bendFrame, projector.lensBend.frame,
                  sizeof(slot.bendFrame));
      std::memcpy(slot.bendPixel, projector.lensBend.pixel,
                  sizeof(slot.bendPixel));
      std::memcpy(slot.bendRadial, projector.lensBend.coeffs,
                  sizeof(slot.bendRadial));
      std::memcpy(slot.bendRational, projector.lensBend.coeffs + 4,
                  sizeof(slot.bendRational));
    }
  }

  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));
  commandBuffer.pushVertexUniformData(0, tbData);
  PhByteArray pbData(reinterpret_cast<const uint8_t *>(&pb), sizeof(pb));
  commandBuffer.pushFragmentUniformData(0, pbData);

  for (size_t i = 0; i < MAX_PROJECTORS; ++i) {
    // The shader stops at projectorCount, so slots past the batch are never
    // sampled, but every declared sampler still has to be bound. Repeat the
    // last one to fill them.
    const PhProjectorRenderData &projector =
        *batch[std::min(i, batch.size() - 1)];
    commandBuffer.bindFragmentSampler(static_cast<uint32_t>(i),
                                      *projector.texture, *projector.sampler);
  }

  // One occlusion map for the whole batch: every projector's is a tile of the
  // scene's shadow atlas, which the lighting carries because the lights read
  // their shadows out of the same texture.
  commandBuffer.bindFragmentSampler(MAX_PROJECTORS,
                                    *materialContext.lighting->shadowAtlas,
                                    *materialContext.lighting->shadowSampler);
}

} // namespace

struct PhMeshRendererComponent3d::Impl {
  std::vector<std::shared_ptr<PhMaterial3dResource>> materials;
  // By slot; null where the saved one draws.
  std::vector<std::shared_ptr<PhMaterial3dResource>> live;

  PhMaterial3dResource *drawnAt(size_t slot) const {
    if (slot < live.size() && live[slot])
      return live[slot].get();
    return slot < materials.size() ? materials[slot].get() : nullptr;
  }

  bool castShadows = true;
  bool receiveShadows = true;
  bool receiveProjectors = true;

  // The geometry lives on the sibling PhMeshComponent3d. Resolve it per draw so
  // adding/removing/swapping the mesh component is picked up with no wiring.
  PhMesh3dResource *resolveMesh(const PhComponent3d &self) const {
    auto *node = self.getNode();
    if (!node)
      return nullptr;
    auto *meshComp = node->getComponent<PhMeshComponent3d>();
    return meshComp ? meshComp->getRenderMesh() : nullptr;
  }
};

struct PhMeshRenderBatch3d::Impl {
  struct Key {
    PhMesh3dResource *mesh = nullptr;
    PhSurfaceMaterial3dResource *material = nullptr;
    // Mirrored instances cull the other faces, so they cannot share a draw.
    bool mirrored = false;

    bool operator==(const Key &) const = default;
  };

  struct KeyHash {
    size_t operator()(const Key &key) const {
      size_t result = std::hash<PhMesh3dResource *>{}(key.mesh);
      result ^= std::hash<PhSurfaceMaterial3dResource *>{}(key.material) +
                0x9e3779b9 + (result << 6) + (result >> 2);
      return result ^ static_cast<size_t>(key.mirrored);
    }
  };

  struct Group {
    Key key;
    std::vector<PhMatrix4f> modelMatrices;
  };

  std::vector<Group> groups;
  std::unordered_map<Key, size_t, KeyHash> groupByKey;
};

PhMeshRenderBatch3d::PhMeshRenderBatch3d() : _impl(std::make_unique<Impl>()) {}

PhMeshRenderBatch3d::~PhMeshRenderBatch3d() = default;

bool PhMeshRenderBatch3d::add(PhMeshRendererComponent3d &renderer,
                              const PhRender3dContext &context) {
  if (context.pass != PhRender3dPass::Opaque ||
      (context.projectors && !context.projectors->empty()) ||
      renderer._impl->materials.size() != 1)
    return false;

  auto *mesh = renderer._impl->resolveMesh(renderer);
  auto *material =
      dynamic_cast<PhSurfaceMaterial3dResource *>(renderer._impl->drawnAt(0));
  if (!mesh || !material || material->isTransparent())
    return false;
  const PhMesh3dResource::View view = mesh->view();
  const auto &subMeshes = view.mesh().getSubMeshes();
  if (subMeshes.size() > 1 ||
      (subMeshes.size() == 1 && subMeshes.front().materialSlotIndex != 0))
    return false;

  auto *node = renderer.getNode();
  const PhMatrix4f world =
      node ? node->getWorldMatrix() : PhMatrix4f::Identity();
  const Impl::Key key{mesh, material, world.determinant() < 0.0f};
  auto [group, inserted] = _impl->groupByKey.emplace(key, _impl->groups.size());
  if (inserted)
    _impl->groups.push_back({key, {}});
  _impl->groups[group->second].modelMatrices.push_back(world);
  return true;
}

void PhMeshRenderBatch3d::flush(const PhRender3dContext &context) {
  PhMaterialRenderContext materialContext;
  materialContext.mvp = PhMatrix4f::Identity();
  materialContext.modelMatrix = PhMatrix4f::Identity();
  materialContext.viewProjection = context.viewProjection;
  materialContext.cameraPosition = context.cameraPosition;
  materialContext.lighting = context.lighting;
  materialContext.shadingMode = context.shadingMode;
  materialContext.sampleCount = context.sampleCount;

  for (const auto &group : _impl->groups) {
    auto *mesh = group.key.mesh;
    auto *material = group.key.material;
    if (!mesh || !material)
      continue;
    // Held for the whole group: a geometry replaced meanwhile (a skin bends one
    // every frame) cannot pair these buffers with its counts.
    const PhMesh3dResource::View view = mesh->view();
    const PhMesh3d &geometry = view.mesh();
    auto *vertexBuffer = view.vertexBuffer();
    auto *indexBuffer = view.indexBuffer();
    if (!vertexBuffer || !indexBuffer)
      continue;

    context.commandBuffer.bindVertexBuffer(0, *vertexBuffer, 0);
    context.commandBuffer.bindIndexBuffer(*indexBuffer, 0, false);
    materialContext.topology = geometry.getTopology();
    materialContext.mirrored = group.key.mirrored;
    const auto &subMeshes = geometry.getSubMeshes();
    const uint32_t indexCount = subMeshes.empty()
                                    ? geometry.getIndexCount()
                                    : subMeshes.front().indexCount;
    const uint32_t firstIndex =
        subMeshes.empty() ? 0 : subMeshes.front().firstIndex;
    const int32_t vertexOffset =
        subMeshes.empty() ? 0 : subMeshes.front().vertexOffset;
    if (group.modelMatrices.size() == 1) {
      materialContext.modelMatrix = group.modelMatrices.front();
      materialContext.mvp =
          context.viewProjection * group.modelMatrices.front();
      if (material->bind(context.commandBuffer, materialContext))
        context.commandBuffer.drawIndexed(indexCount, 1, firstIndex,
                                          vertexOffset, 0);
      continue;
    }
    for (size_t first = 0; first < group.modelMatrices.size();
         first += PhSurfaceMaterial3dResource::MaxInstancesPerDraw) {
      const size_t count =
          std::min(PhSurfaceMaterial3dResource::MaxInstancesPerDraw,
                   group.modelMatrices.size() - first);
      const std::span<const PhMatrix4f> instances(
          group.modelMatrices.data() + first, count);
      if (!material->bindInstanced(context.commandBuffer, materialContext,
                                   instances))
        continue;
      context.commandBuffer.drawIndexed(indexCount,
                                        static_cast<uint32_t>(count),
                                        firstIndex, vertexOffset, 0);
    }
  }

  _impl->groups.clear();
  _impl->groupByKey.clear();
}

PhMeshRendererComponent3d::PhMeshRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhMeshRendererComponent3d::~PhMeshRendererComponent3d() = default;

void PhMeshRendererComponent3d::setMaterials(
    std::vector<std::shared_ptr<PhMaterial3dResource>> materials) {
  _impl->materials = std::move(materials);
  notifyPropertyChanged("materials");
}

std::vector<std::shared_ptr<PhMaterial3dResource>>
PhMeshRendererComponent3d::getMaterials() const {
  return _impl->materials;
}

void PhMeshRendererComponent3d::setMaterialAt(
    uint32_t slotIndex, std::shared_ptr<PhMaterial3dResource> material) {
  if (slotIndex >= _impl->materials.size()) {
    _impl->materials.resize(slotIndex + 1);
  }
  _impl->materials[slotIndex] = std::move(material);
  notifyPropertyChanged("materials");
}

std::shared_ptr<PhMaterial3dResource>
PhMeshRendererComponent3d::getMaterialAt(uint32_t slotIndex) const {
  if (slotIndex >= _impl->materials.size()) {
    return nullptr;
  }
  return _impl->materials[slotIndex];
}

void PhMeshRendererComponent3d::setLiveMaterialAt(
    uint32_t slotIndex, std::shared_ptr<PhMaterial3dResource> material) {
  if (slotIndex >= _impl->live.size()) {
    if (!material)
      return;
    _impl->live.resize(slotIndex + 1);
  }
  _impl->live[slotIndex] = std::move(material);
  while (!_impl->live.empty() && !_impl->live.back())
    _impl->live.pop_back();
}

std::shared_ptr<PhMaterial3dResource>
PhMeshRendererComponent3d::getLiveMaterialAt(uint32_t slotIndex) const {
  return slotIndex < _impl->live.size() ? _impl->live[slotIndex] : nullptr;
}

void PhMeshRendererComponent3d::render3d(const PhRender3dContext &context) {
  if (context.meshBatch && context.meshBatch->add(*this, context))
    return;

  PhMesh3dResource *mesh = _impl->resolveMesh(*this);
  if (!mesh) {
    return;
  }
  // Held for the whole draw (see PhMesh3dResource::View).
  const PhMesh3dResource::View view = mesh->view();
  const PhMesh3d &geometry = view.mesh();

  PhGpuCommandBuffer &commandBuffer = context.commandBuffer;

  PhMatrix4f modelMatrix =
      getNode() ? getNode()->getWorldMatrix() : PhMatrix4f::Identity();

  PhMaterialRenderContext ctx;
  ctx.mvp = context.viewProjection * modelMatrix;
  ctx.modelMatrix = modelMatrix;
  ctx.viewProjection = context.viewProjection;
  ctx.cameraPosition = context.cameraPosition;
  ctx.lighting = context.lighting;
  ctx.shadingMode = context.shadingMode;
  ctx.topology = geometry.getTopology();
  ctx.sampleCount = context.sampleCount;
  ctx.mirrored = modelMatrix.determinant() < 0.0f;

  auto *vb = view.vertexBuffer();
  auto *ib = view.indexBuffer();
  if (!vb || !ib) {
    return;
  }

  commandBuffer.bindVertexBuffer(0, *vb, 0);
  commandBuffer.bindIndexBuffer(*ib, 0, false);

  // A material draws only in its own pass: opaque materials in the opaque pass,
  // transparent ones in the transparent pass, so alpha surfaces composite over
  // the opaque depth laid down first.
  const bool wantTransparent = context.pass == PhRender3dPass::Transparent;
  auto matchesPass = [&](PhMaterial3dResource *mat) {
    return mat && mat->isTransparent() == wantTransparent;
  };

  // What this pass draws: each slot over the whole mesh when it has no
  // submeshes (Unity-style layers, e.g. base + outline), else each submesh
  // with its slot's material.
  struct Draw {
    PhMaterial3dResource *material = nullptr;
    uint32_t indexCount = 0;
    uint32_t firstIndex = 0;
    int32_t vertexOffset = 0;
  };
  std::vector<Draw> draws;
  const auto &subMeshes = geometry.getSubMeshes();
  if (subMeshes.empty()) {
    for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
      if (auto *mat = _impl->drawnAt(slot); matchesPass(mat))
        draws.push_back({mat, geometry.getIndexCount(), 0, 0});
  } else {
    for (const auto &sub : subMeshes)
      if (auto *mat = _impl->drawnAt(sub.materialSlotIndex); matchesPass(mat))
        draws.push_back(
            {mat, sub.indexCount, sub.firstIndex, sub.vertexOffset});
  }
  if (wantTransparent)
    std::ranges::stable_sort(draws, {}, [](const Draw &draw) {
      return draw.material->getRenderOrder();
    });
  for (const Draw &draw : draws) {
    // Skip the draw when the pipeline is not ready, else SDL_GPU asserts on
    // an indexed draw with no pipeline bound.
    if (!draw.material->bind(commandBuffer, ctx))
      continue;
    commandBuffer.drawIndexed(draw.indexCount, 1, draw.firstIndex,
                              draw.vertexOffset, 0);
  }

  // Projector overlays composite onto the opaque surfaces only; a translucent
  // material's blended pass does not receive them, and lines are no surface.
  if (wantTransparent || ctx.topology != PhMesh3d::Topology::Triangles)
    return;
  if (!_impl->receiveProjectors || !context.projectors ||
      context.projectors->empty() || !ensureProjectorPipeline(ctx.sampleCount))
    return;
  // Every projector reads its occlusion out of the shared atlas, so without one
  // there is nothing to sample and the pass is skipped rather than binding
  // whatever happens to be lying around.
  if (!context.lighting || !context.lighting->shadowAtlas ||
      !context.lighting->shadowSampler)
    return;

  std::vector<const PhProjectorRenderData *> active;
  active.reserve(context.projectors->size());
  for (const auto &projector : *context.projectors)
    if (projector.texture && projector.sampler)
      active.push_back(&projector);

  // One pass shades a whole batch, so the mesh is drawn once for every
  // MAX_PROJECTORS projectors instead of once per projector. Batches composite
  // in order, exactly as the per-projector passes did.
  //
  // A batch is also cut where the blend mode changes: one draw has one blend
  // state, and the order projectors composite in is what makes the result
  // defined, so they cannot be regrouped by mode.
  for (size_t first = 0; first < active.size();) {
    size_t count = 1;
    while (count < MAX_PROJECTORS && first + count < active.size() &&
           active[first + count]->blendMode == active[first]->blendMode)
      ++count;
    bindProjectorBatch(commandBuffer, ctx,
                       std::span(active).subspan(first, count));
    first += count;
    if (subMeshes.empty()) {
      commandBuffer.drawIndexed(geometry.getIndexCount(), 1, 0, 0, 0);
    } else {
      for (const auto &sub : subMeshes)
        commandBuffer.drawIndexed(sub.indexCount, 1, sub.firstIndex,
                                  sub.vertexOffset, 0);
    }
  }
}

bool PhMeshRendererComponent3d::hasLiveContent() const {
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot); mat && mat->hasLiveTexture())
      return true;
  return false;
}

void PhMeshRendererComponent3d::onUpdateContent() {
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot))
      mat->updateTextures();
}

bool PhMeshRendererComponent3d::drawsInPass(PhRender3dPass pass) const {
  // Scene geometry is lit, so it belongs before tone mapping, never in the
  // overlay pass.
  if (pass == PhRender3dPass::Overlay)
    return false;

  bool anyOpaque = false;
  bool anyTransparent = false;
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot)) {
      if (mat->isTransparent())
        anyTransparent = true;
      else
        anyOpaque = true;
    }
  if (pass == PhRender3dPass::Transparent)
    return anyTransparent;
  // Opaque pass draws every opaque material; a renderer with no material at all
  // keeps its default (harmless) opaque traversal.
  return anyOpaque || !anyTransparent;
}

int PhMeshRendererComponent3d::transparentOrder() const {
  std::optional<int> lowest;
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot); mat && mat->isTransparent())
      lowest = std::min(lowest.value_or(mat->getRenderOrder()),
                        mat->getRenderOrder());
  return lowest.value_or(0);
}

uint64_t PhMeshRendererComponent3d::depthSignature() const {
  // Not in the depth pass: one that stops casting has to clear what is cached.
  if (!_impl->castShadows)
    return 0;
  PhMesh3dResource *mesh = _impl->resolveMesh(*this);
  if (!mesh || mesh->getTopology() != PhMesh3d::Topology::Triangles)
    return 0;

  // Which mesh, which revision of its data, and where it sits: exactly the
  // inputs renderDepth3d rasterizes.
  uint64_t signature = 0;
  PhHash::combine(signature, reinterpret_cast<uintptr_t>(mesh));
  PhHash::combine(signature, mesh->getVersion());
  const PhMatrix4f model =
      getNode() ? getNode()->getWorldMatrix() : PhMatrix4f::Identity();
  PhHash::combineFloats(signature, model.data(), 16);
  // And what cuts it out: a texture that comes up, a cutoff that moves.
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *material = _impl->drawnAt(slot))
      if (const auto cutout = material->shadowCutout()) {
        PhHash::combine(signature,
                        reinterpret_cast<uintptr_t>(cutout->texture.get()));
        PhHash::combine(signature,
                        cutout->texture && cutout->texture->isGpuReady());
        const float values[6] = {cutout->cutoff,     cutout->alpha,
                                 cutout->scale.x(),  cutout->scale.y(),
                                 cutout->offset.x(), cutout->offset.y()};
        PhHash::combineFloats(signature, values, 6);
      }
  return signature;
}

void PhMeshRendererComponent3d::renderDepth3d(
    const PhDepthRender3dContext &context) {
  if (!_impl->castShadows)
    return;
  PhMesh3dResource *mesh = _impl->resolveMesh(*this);
  // Lines occlude nothing: a depth map is surfaces seen from the light.
  if (!mesh ||
      mesh->view().mesh().getTopology() != PhMesh3d::Topology::Triangles ||
      !ensureProjectorDepthPipeline(false)) {
    return;
  }

  const PhMesh3dResource::View view = mesh->view();
  const PhMesh3d &geometry = view.mesh();
  auto *vb = view.vertexBuffer();
  auto *ib = view.indexBuffer();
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
  commandBuffer.bindVertexBuffer(0, *vb, 0);
  commandBuffer.bindIndexBuffer(*ib, 0, false);
  int bound = -1;
  const auto draw = [&](size_t slot, uint32_t indexCount, uint32_t firstIndex,
                        int32_t vertexOffset) {
    // Cut out by the slot's material where it says so and its texture is up;
    // else solid, as before it is.
    const auto *material = _impl->drawnAt(slot);
    const auto cutout = material ? material->shadowCutout() : std::nullopt;
    const bool cut = cutout && cutout->texture &&
                     cutout->texture->isGpuReady() &&
                     ensureProjectorDepthPipeline(true);
    if (bound != static_cast<int>(cut)) {
      commandBuffer.bindGraphicsPipeline(*cache.depthPipeline[cut]);
      commandBuffer.pushVertexUniformData(0, tbData);
      bound = cut;
    }
    if (cut) {
      auto *texture = cutout->texture->getGpuTexture();
      auto *sampler = cutout->texture->getGpuSampler();
      if (!texture || !sampler)
        return;
      commandBuffer.bindFragmentSampler(0, *texture, *sampler);
      const float block[8] = {cutout->scale.x(),
                              cutout->scale.y(),
                              cutout->offset.x(),
                              cutout->offset.y(),
                              cutout->cutoff,
                              cutout->alpha,
                              0.0f,
                              0.0f};
      commandBuffer.pushFragmentUniformData(
          0,
          PhByteArray(reinterpret_cast<const uint8_t *>(block), sizeof(block)));
    }
    commandBuffer.drawIndexed(indexCount, 1, firstIndex, vertexOffset, 0);
  };

  const auto &subMeshes = geometry.getSubMeshes();
  if (subMeshes.empty()) {
    // Every slot draws the whole mesh: a hole only where all of them have one
    // would need them together, so the first slot's material says.
    draw(0, geometry.getIndexCount(), 0, 0);
  } else {
    for (const auto &sub : subMeshes)
      draw(sub.materialSlotIndex, sub.indexCount, sub.firstIndex,
           sub.vertexOffset);
  }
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
  // No nodePreset: the "Mesh" preset lives on PhMeshComponent3d, which pulls
  // this renderer in as a companion so a mesh node is drawable by default.
  PhType<PhMeshRendererComponent3d>("MeshRendererComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::Unique, true)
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
      // Materials are stored as resource references (ids), resolved on load.
      // Imported model parts are published into the ResourceServer with stable
      // ids, so these edit as an ordinary object reference list in the
      // inspector. The mesh lives on the sibling PhMeshComponent3d.
      .property("materials", &PhMeshRendererComponent3d::getMaterials,
                &PhMeshRendererComponent3d::setMaterials)
      .meta(PhMeta::RefElement, "Material3dResource");
}

void PhMeshRendererComponent3d::onStart() {}

void PhMeshRendererComponent3d::onStop() {}
