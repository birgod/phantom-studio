#include "PhSurfaceMaterial3dResource.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhLighting3d.hpp"
#include "PhMesh3dResource.hpp"
#include "PhPostProcessChain.hpp"
#include "PhReflection.hpp"
#include "PhTextureResource.hpp"
#include <cstddef>
#include <cstring>
#include <map>
#include <string>
#include <tuple>

// Vertex uniform block, matching surface.vert.hlsl TransformBlock.
struct SurfaceTransformBlock {
  float mvp[16];
  float model[16];
};
static_assert(sizeof(SurfaceTransformBlock) == 128,
              "SurfaceTransformBlock must be 128 bytes");

struct SurfaceInstancedTransformBlock {
  float viewProjection[16];
  float models[PhSurfaceMaterial3dResource::MaxInstancesPerDraw][16];
};
static_assert(sizeof(SurfaceInstancedTransformBlock) == 2112,
              "SurfaceInstancedTransformBlock must stay below SDL's 4 KiB UBO "
              "section");

namespace {

// One pipeline per distinct GPU state, shared by every material that lands on
// the same key. The white fallback texture is shared the same way.
struct SurfacePipelineEntry {
  std::unique_ptr<PhGpuShader> shader;
  std::shared_ptr<PhGpuPipeline> pipeline;
};

// Key: (fragment shader, doubleSided, transparent, sampleCount, instanced).
using SurfacePipelineKey =
    std::tuple<std::string, bool, bool, PhGpuSampleCount, bool>;

struct SurfacePipelineCache {
  std::map<SurfacePipelineKey, SurfacePipelineEntry> pipelines;
  std::shared_ptr<PhTextureResource> fallbackTex;
  // The server whose teardown this cache is hooked into; null once torn down.
  PhGpuServer *teardownServer = nullptr;
};

SurfacePipelineCache &surfacePipelineCache() {
  static SurfacePipelineCache cache;
  return cache;
}

// The cache outlives the GPU server, so its GPU objects must be dropped before
// the device they belong to is destroyed.
void ensureTeardownRegistered(PhGpuServer &server) {
  auto &cache = surfacePipelineCache();
  if (cache.teardownServer == &server)
    return;
  cache.teardownServer = &server;
  server.addDeviceTeardownHandler([] {
    auto &cache = surfacePipelineCache();
    cache.pipelines.clear();
    cache.fallbackTex.reset();
    cache.teardownServer = nullptr;
  });
}

} // namespace

struct PhSurfaceMaterial3dResource::Impl {
  // Non-owning views into the process-wide cache, which owns them and drops
  // them at device teardown. A material must not extend their lifetime past
  // the GPU device, so these are raw and refreshed by ensurePipeline().
  PhGpuPipeline *pipeline = nullptr;
  PhGpuPipeline *instancedPipeline = nullptr;
  const PhTextureResource *fallbackTex = nullptr;

  bool doubleSided = true;
  bool transparent = false;
};

PhSurfaceMaterial3dResource::PhSurfaceMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhSurfaceMaterial3dResource::~PhSurfaceMaterial3dResource() = default;

bool PhSurfaceMaterial3dResource::getDoubleSided() const {
  return _impl->doubleSided;
}
void PhSurfaceMaterial3dResource::setDoubleSided(bool v) {
  if (_impl->doubleSided == v)
    return;
  _impl->doubleSided = v;
  invalidatePipeline();
  notifyPropertyChanged("doubleSided");
}

bool PhSurfaceMaterial3dResource::getTransparent() const {
  return _impl->transparent;
}
void PhSurfaceMaterial3dResource::setTransparent(bool v) {
  if (_impl->transparent == v)
    return;
  _impl->transparent = v;
  invalidatePipeline();
  notifyPropertyChanged("transparent");
}

void PhSurfaceMaterial3dResource::invalidatePipeline() {
  _impl->pipeline = nullptr;
  _impl->instancedPipeline = nullptr;
}

void PhSurfaceMaterial3dResource::bindTexture(
    PhGpuCommandBuffer &cb, uint32_t slot,
    const std::shared_ptr<PhTextureResource> &texture) const {
  const PhTextureResource *t =
      (texture && texture->isGpuReady()) ? texture.get() : _impl->fallbackTex;
  if (!t || !t->isGpuReady())
    return;
  auto *gpuTexture = t->getGpuTexture();
  auto *sampler = t->getGpuSampler();
  if (gpuTexture && sampler)
    cb.bindFragmentSampler(slot, *gpuTexture, *sampler);
}

bool PhSurfaceMaterial3dResource::ensurePipeline(bool instanced) {
  PhGpuPipeline *&activePipeline =
      instanced ? _impl->instancedPipeline : _impl->pipeline;
  if (activePipeline && activePipeline->isValid())
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto &cache = surfacePipelineCache();
  ensureTeardownRegistered(*gs);

  if (!cache.fallbackTex) {
    auto fallbackImg = std::make_shared<PhImage>(1, 1, PhImage::Format::RGBA8);
    const uint8_t white[4] = {255, 255, 255, 255};
    std::memcpy(fallbackImg->data(), white, 4);
    auto fallbackTex = std::make_shared<PhImageTextureResource>();
    fallbackTex->setImage(fallbackImg);
    fallbackTex->prepareGpuResources();
    cache.fallbackTex = std::move(fallbackTex);
  }
  _impl->fallbackTex = cache.fallbackTex.get();

  // Single-sampled: the scene's HDR target has no MSAA, because the post
  // chain's FXAA replaced it and a resolved depth buffer could not be shared
  // with the overlay pass.
  const SurfacePipelineKey key{fragmentShaderName(), _impl->doubleSided,
                               _impl->transparent, PhGpuSampleCount::Count1,
                               instanced};
  auto &entry = cache.pipelines[key];
  if (!entry.pipeline || !entry.pipeline->isValid()) {
    const std::string vertPath = instanced
                                     ? "exe://shader/surface_instanced.vert.spv"
                                     : "exe://shader/surface.vert.spv";
    const std::string fragPath =
        std::string("exe://shader/") + fragmentShaderName() + ".frag.spv";

    auto gpuShader = device->newShader();
    if (!gpuShader->loadVertexBytecodeFromFile(vertPath) ||
        !gpuShader->loadFragmentBytecodeFromFile(fragPath))
      return false;
    gpuShader->setVertexUniformBufferCount(1);
    gpuShader->setFragmentSamplerCount(fragmentSamplerCount());
    // 0: per-draw material parameters, 1: per-frame scene lighting.
    gpuShader->setFragmentUniformBufferCount(usesLighting() ? 2 : 1);
    if (!gpuShader->create() || !gpuShader->isValid())
      return false;

    auto pipeline = device->newPipeline();
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = gpuShader.get();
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

    // Lit surfaces render into the scene's HDR target; tone mapping happens
    // later, in the post-process chain.
    desc.colorAttachmentFormats.push_back(PhPostProcessChain::HdrFormat);
    desc.sampleCount = std::get<3>(key);
    desc.cullMode = !std::get<1>(key); // cull back faces when single-sided
    desc.depthTestEnable = true;
    // Transparent surfaces test depth (so they hide behind opaque geometry) but
    // do not write it, so overlapping alpha layers all composite instead of one
    // occluding the rest.
    const bool transparent = std::get<2>(key);
    desc.depthWriteEnable = !transparent;
    if (transparent) {
      desc.blendEnable = true;
      desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
      desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
      desc.colorBlendOp = PhGpuBlendOp::Add;
      desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
      desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
      desc.alphaBlendOp = PhGpuBlendOp::Add;
    }
    desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

    pipeline->setDescriptor(desc);
    if (!pipeline->create())
      return false;

    entry.shader = std::move(gpuShader);
    entry.pipeline = std::move(pipeline);
  }

  activePipeline = entry.pipeline.get();
  return true;
}

bool PhSurfaceMaterial3dResource::bind(PhGpuCommandBuffer &cb,
                                       const PhMaterialRenderContext &ctx) {
  if (!ensurePipeline(false))
    return false;
  cb.bindGraphicsPipeline(*_impl->pipeline);

  SurfaceTransformBlock tb{};
  std::memcpy(tb.mvp, ctx.mvp.data(), sizeof(tb.mvp));
  std::memcpy(tb.model, ctx.modelMatrix.data(), sizeof(tb.model));
  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));
  cb.pushVertexUniformData(0, tbData);

  bindParameters(cb, ctx);
  bindSceneLighting(cb, ctx);
  return true;
}

bool PhSurfaceMaterial3dResource::bindInstanced(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
    std::span<const PhMatrix4f> modelMatrices) {
  if (modelMatrices.empty() || modelMatrices.size() > MaxInstancesPerDraw ||
      !ensurePipeline(true))
    return false;
  cb.bindGraphicsPipeline(*_impl->instancedPipeline);

  SurfaceInstancedTransformBlock tb{};
  std::memcpy(tb.viewProjection, ctx.viewProjection.data(),
              sizeof(tb.viewProjection));
  for (size_t i = 0; i < modelMatrices.size(); ++i)
    std::memcpy(tb.models[i], modelMatrices[i].data(), sizeof(tb.models[i]));
  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));
  cb.pushVertexUniformData(0, tbData);

  bindParameters(cb, ctx);
  bindSceneLighting(cb, ctx);
  return true;
}

void PhSurfaceMaterial3dResource::bindSceneLighting(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  if (!usesLighting())
    return;

  const PhEnvironmentRenderData *environment =
      ctx.lighting ? ctx.lighting->environment : nullptr;

  if (usesEnvironment()) {
    const uint32_t slot = environmentSamplerSlot();
    if (environment && environment->irradiance && environment->reflection &&
        environment->mapSampler) {
      cb.bindFragmentSampler(slot, *environment->irradiance,
                             *environment->mapSampler);
      cb.bindFragmentSampler(slot + 1, *environment->reflection,
                             *environment->mapSampler);
    } else {
      // Every declared sampler has to be bound whether or not the shader reads
      // it, so the white fallback stands in. The block's environment flag is
      // what actually keeps it out of the shading.
      bindTexture(cb, slot, nullptr);
      bindTexture(cb, slot + 1, nullptr);
    }
  }

  PhLightUniformBlock lb{};
  phPackLighting(ctx.lighting, lb);
  // An environment that has not finished convolving yet must not be read.
  if (!environment || !environment->irradiance || !environment->reflection)
    lb.environment[3] = 0.0f;
  PhByteArray lbData(reinterpret_cast<const uint8_t *>(&lb), sizeof(lb));
  cb.pushFragmentUniformData(1, lbData);
}

PH_REGISTRATION {
  PhType<PhSurfaceMaterial3dResource>("SurfaceMaterial3dResource")
      .module("Resource")
      .base_class<PhMaterial3dResource>()
      .property("doubleSided", &PhSurfaceMaterial3dResource::getDoubleSided,
                &PhSurfaceMaterial3dResource::setDoubleSided)
      .property("transparent", &PhSurfaceMaterial3dResource::getTransparent,
                &PhSurfaceMaterial3dResource::setTransparent);
}
