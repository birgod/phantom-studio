#include "scene/3d/PhOutlineRenderer.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuSettings.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhViewSides.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhSceneWalks3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <vector>

namespace {

struct OutlineBlock {
  float color[4];
  float texelSize[2];
  float thickness;
  float pad;
};
static_assert(sizeof(OutlineBlock) == 32);

// One shape, everywhere it is.
struct MeshDraw {
  // Taken when collected and held until drawn (see PhMesh3dResource::View).
  PhMesh3dResource::View mesh;
  std::vector<PhMatrix4f> worlds;
};

// PH_MAX_INSTANCES in outline_mask.vert.hlsl
constexpr size_t kMaxInstances = 32;

struct TransformBlock {
  float viewProjection[16];
  float models[kMaxInstances][16];
};

// What it is seen by.
struct Seen {
  PhMatrix4f viewProjection;
  float width = 0.0f;
  float height = 0.0f;
  float meshError = 0.0f;
};

void collectDraws(PhNode3d *root, const Seen &by, const PhViewSides &sides,
                  std::vector<MeshDraw> &out,
                  std::unordered_map<const void *, size_t> &byShape) {
  PhSceneWalks3d::eachShown(root, [&](const PhNode3d &node, uint32_t) {
    PhSceneWalks3d::eachEnabledOn(node, [&](const PhComponent3d &component) {
      const auto *drawn = dynamic_cast<const PhMeshComponent3d *>(&component);
      PhMesh3dResource *mesh = drawn ? drawn->renderMesh() : nullptr;
      if (!mesh)
        return;
      const PhMatrix4f world = node.worldMatrix();
      if (!sides.mayShow(mesh->localBounds().transformed(world)))
        return;
      PhMesh3dResource::View view = mesh->viewSeen(
          by.viewProjection * world, by.width, by.height, by.meshError);
      if (!view || !view.vertexBuffer() || !view.indexBuffer())
        return;
      const auto [at, isNew] = byShape.try_emplace(view.shape(), out.size());
      if (isNew)
        out.push_back({std::move(view), {}});
      out[at->second].worlds.push_back(world);
    });
    return true;
  });
}

} // namespace

struct PhOutlineRenderer::Impl {
  std::unique_ptr<PhGpuTexture> maskTarget;
  std::unique_ptr<PhGpuSampler> sampler;

  std::unique_ptr<PhGpuShader> maskShader;
  // [PhMeshVertexLayout][PhMesh3d::Topology]: a selected drawing outlines its
  // lines.
  std::array<std::array<std::shared_ptr<PhGpuPipeline>, 2>, 2> maskPipelines;
  std::shared_ptr<PhGpuPipeline> &maskPipelineOf(PhMesh3d::Topology topology,
                                                 PhMeshVertexLayout layout) {
    return maskPipelines[static_cast<size_t>(layout)]
                        [static_cast<size_t>(topology)];
  }
  std::unique_ptr<PhGpuShader> compositeShader;
  std::shared_ptr<PhGpuPipeline> compositePipeline;

  int width = 0;
  int height = 0;
  PhColor color{1.0f, 0.6f, 0.1f, 1.0f};
  float thickness = 3.0f;

  bool ensurePipelines();
};

PhOutlineRenderer::PhOutlineRenderer() : _impl(std::make_unique<Impl>()) {}
PhOutlineRenderer::~PhOutlineRenderer() = default;

void PhOutlineRenderer::setColor(const PhColor &color) { _impl->color = color; }
void PhOutlineRenderer::setThickness(float pixels) {
  _impl->thickness = pixels;
}

void PhOutlineRenderer::setSize(int width, int height) {
  if (_impl->width == width && _impl->height == height && _impl->maskTarget)
    return;

  _impl->maskTarget.reset();
  _impl->width = 0;
  _impl->height = 0;

  if (width <= 0 || height <= 0)
    return;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return;

  auto mask = gs->device()->newTexture();
  if (!mask)
    return;
  mask->setType(PhGpuTextureType::Texture2D);
  mask->setFormat(PhGpuTextureFormat::R8);
  mask->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  mask->setSize(width, height);
  mask->setMipLevels(1);
  mask->setClearColor(PhColor::Transparent);
  if (!mask->create())
    return;

  _impl->maskTarget = std::move(mask);
  _impl->width = width;
  _impl->height = height;
}

bool PhOutlineRenderer::Impl::ensurePipelines() {
  if (maskShader && compositePipeline && sampler)
    return true;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  if (!sampler) {
    auto smp = device->newSampler();
    smp->setMinFilter(PhGpuSamplerFilter::Nearest);
    smp->setMagFilter(PhGpuSamplerFilter::Nearest);
    smp->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    smp->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    smp->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!smp->create()) {
      PH_LOG_ERROR("PhOutlineRenderer: sampler create failed");
      return false;
    }
    sampler = std::move(smp);
  }

  if (!maskShader) {
    auto shader = device->newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/outline_mask.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(
            "exe://shader/outline_mask.frag.spv")) {
      PH_LOG_ERROR("PhOutlineRenderer: failed to load mask shaders");
      return false;
    }
    shader->setVertexUniformBufferCount(1);
    shader->setFragmentSamplerCount(0);
    shader->setFragmentUniformBufferCount(0);
    if (!shader->create() || !shader->isValid())
      return false;

    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shader.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleList;
    desc.colorAttachmentFormats = {PhGpuTextureFormat::R8};
    desc.sampleCount = PhGpuSampleCount::Count1;

    for (const auto topology :
         {PhMesh3d::Topology::Triangles, PhMesh3d::Topology::Lines})
      for (const auto layout :
           {PhMeshVertexLayout::Full, PhMeshVertexLayout::Packed}) {
        desc.topology = topology == PhMesh3d::Topology::Lines
                            ? PhGpuPrimitiveTopology::LineList
                            : PhGpuPrimitiveTopology::TriangleList;
        desc.vertexBindings.clear();
        desc.vertexAttributes.clear();
        phTakeMeshVertices(desc, layout, {PhMeshVertexPart::Position});
        auto pipeline = device->newPipeline();
        pipeline->setDescriptor(desc);
        if (!pipeline->create()) {
          PH_LOG_ERROR("PhOutlineRenderer: mask pipeline create failed");
          return false;
        }
        maskPipelineOf(topology, layout) = std::move(pipeline);
      }
    maskShader = std::move(shader);
  }

  if (!compositePipeline) {
    auto shader = device->newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/fullscreen.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(
            "exe://shader/outline_edge.frag.spv")) {
      PH_LOG_ERROR("PhOutlineRenderer: failed to load composite shaders");
      return false;
    }
    shader->setVertexUniformBufferCount(0);
    shader->setFragmentSamplerCount(1);
    shader->setFragmentUniformBufferCount(1);
    if (!shader->create() || !shader->isValid())
      return false;

    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shader.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleList;
    desc.colorAttachmentFormats = {PhGpuTextureFormat::RGBA8};
    desc.sampleCount = PhGpuSampleCount::Count1;
    desc.blendEnable = true;
    desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
    desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    desc.colorBlendOp = PhGpuBlendOp::Add;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    desc.alphaBlendOp = PhGpuBlendOp::Add;

    auto pipeline = device->newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create()) {
      PH_LOG_ERROR("PhOutlineRenderer: composite pipeline create failed");
      return false;
    }
    compositeShader = std::move(shader);
    compositePipeline = std::move(pipeline);
  }

  return true;
}

bool PhOutlineRenderer::renderMask(PhGpuCommandBuffer &cb,
                                   const std::vector<PhNode3d *> &selectedNodes,
                                   const PhMatrix4f &viewProjection,
                                   float coarseness) {
  if (!_impl->maskTarget || !_impl->ensurePipelines())
    return false;

  std::vector<MeshDraw> draws;
  std::unordered_map<const void *, size_t> byShape;
  const PhViewSides sides(viewProjection);
  const auto *settings = PhSettingsServer::section<PhGpuSettings>();
  const Seen by{viewProjection, static_cast<float>(_impl->width),
                static_cast<float>(_impl->height),
                (settings ? settings->meshError : 1.0f) * coarseness};
  for (auto *node : selectedNodes)
    collectDraws(node, by, sides, draws, byShape);
  if (draws.empty())
    return false;

  PhGpuColorTargetInfo colorTarget;
  colorTarget.texture = _impl->maskTarget.get();
  colorTarget.clearColor = PhColor::Transparent;
  colorTarget.clear = true;
  colorTarget.store = true;

  if (!cb.beginRenderPass(&colorTarget, 1, nullptr))
    return false;

  TransformBlock block;
  std::memcpy(block.viewProjection, viewProjection.data(),
              sizeof(block.viewProjection));
  const PhGpuPipeline *bound = nullptr;
  for (const auto &d : draws) {
    PhGpuPipeline &pipeline =
        *_impl->maskPipelineOf(d.mesh.mesh().topology(), d.mesh.vertexLayout());
    if (bound != &pipeline) {
      cb.bindGraphicsPipeline(pipeline);
      bound = &pipeline;
    }
    cb.bindVertexBuffer(0, *d.mesh.vertexBuffer(), 0);
    cb.bindIndexBuffer(*d.mesh.indexBuffer(), 0, false);
    const auto &subs = d.mesh.mesh().subMeshes();
    for (size_t first = 0; first < d.worlds.size(); first += kMaxInstances) {
      const size_t count = std::min(kMaxInstances, d.worlds.size() - first);
      for (size_t i = 0; i < count; ++i)
        std::memcpy(block.models[i], d.worlds[first + i].data(),
                    sizeof(block.models[i]));
      // Only as far as it is filled, as most shapes are there once.
      cb.pushVertexUniformData(
          0, PhByteArray(reinterpret_cast<const uint8_t *>(&block),
                         sizeof(block.viewProjection) +
                             count * sizeof(block.models[0])));
      const auto instances = static_cast<uint32_t>(count);
      if (subs.empty())
        cb.drawIndexed(d.mesh.mesh().indexCount(), instances, 0, 0, 0);
      for (const auto &sub : subs)
        cb.drawIndexed(sub.indexCount, instances, sub.firstIndex,
                       sub.vertexOffset, 0);
    }
  }
  cb.endRenderPass();
  return true;
}

bool PhOutlineRenderer::composite(PhGpuCommandBuffer &cb,
                                  PhGpuTexture &colorTarget, float pixelRatio) {
  if (!_impl->maskTarget || !_impl->ensurePipelines())
    return false;

  PhGpuColorTargetInfo color;
  color.texture = &colorTarget;
  color.clear = false;
  color.store = true;

  if (!cb.beginRenderPass(&color, 1, nullptr))
    return false;

  cb.bindGraphicsPipeline(*_impl->compositePipeline);
  cb.bindFragmentSampler(0, *_impl->maskTarget, *_impl->sampler);

  OutlineBlock block{};
  block.color[0] = _impl->color.r;
  block.color[1] = _impl->color.g;
  block.color[2] = _impl->color.b;
  block.color[3] = _impl->color.a;
  block.texelSize[0] = _impl->width > 0 ? 1.0f / _impl->width : 0.0f;
  block.texelSize[1] = _impl->height > 0 ? 1.0f / _impl->height : 0.0f;
  block.thickness = _impl->thickness * pixelRatio;
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));

  cb.draw(3);
  cb.endRenderPass();
  return true;
}

void PhOutlineRenderer::invalidate() {
  _impl->maskPipelines = {};
  _impl->compositePipeline.reset();
  _impl->maskShader.reset();
  _impl->compositeShader.reset();
  _impl->sampler.reset();
  _impl->maskTarget.reset();
  _impl->width = 0;
  _impl->height = 0;
}
