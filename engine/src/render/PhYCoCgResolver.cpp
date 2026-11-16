#include "render/PhYCoCgResolver.hpp"

#include "PhEngine.hpp"
#include "core/PhColor.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"

namespace {

// Cached for the whole process: the pass has no per-caller state, so a second
// Hap Q texture has nothing of its own to build. Dropped at device teardown,
// since the cache outlives the device it belongs to.
//
// One pipeline per variant: with and without the separate alpha plane. They
// differ only in a sampler and a define, but a bound sampler count is part of
// the pipeline, so they cannot share one.
struct ResolveVariant {
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuPipeline> pipeline;
};

struct ResolveCache {
  ResolveVariant variants[2]; // [0] = no alpha, [1] = alpha
  PhGpuServer *teardownServer = nullptr;
};

ResolveCache &resolveCache() {
  static ResolveCache cache;
  return cache;
}

PhGpuPipeline *ensurePipeline(bool withAlpha) {
  auto &cache = resolveCache();
  ResolveVariant &variant = cache.variants[withAlpha ? 1 : 0];
  if (variant.pipeline && variant.pipeline->isValid())
    return variant.pipeline.get();

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;
  auto *device = gs->getDevice();

  if (cache.teardownServer != gs) {
    cache.teardownServer = gs;
    gs->addDeviceTeardownHandler([] {
      auto &cache = resolveCache();
      for (ResolveVariant &variant : cache.variants) {
        variant.pipeline.reset();
        variant.shader.reset();
      }
      cache.teardownServer = nullptr;
    });
  }

  const char *fragment = withAlpha ? "exe://shader/ycocg_resolve_alpha.frag.spv"
                                   : "exe://shader/ycocg_resolve.frag.spv";
  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(fragment)) {
    PH_LOG_ERROR("PhYCoCgResolver: failed to load shaders");
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  // The declared sampler count has to match the shader, or binding the second
  // one fails at draw time rather than here.
  shader->setFragmentSamplerCount(withAlpha ? 2 : 1);
  shader->setFragmentUniformBufferCount(0);
  if (!shader->create() || !shader->isValid())
    return nullptr;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {PhGpuTextureFormat::RGBA8};
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhYCoCgResolver: pipeline create failed");
    return nullptr;
  }

  variant.shader = std::move(shader);
  variant.pipeline = std::move(pipeline);
  return variant.pipeline.get();
}

} // namespace

bool PhYCoCgResolver::resolve(PhGpuCommandBuffer &commandBuffer,
                              PhGpuTexture &source, PhGpuSampler &sourceSampler,
                              PhGpuTexture &destination, PhGpuTexture *alpha,
                              PhGpuSampler *alphaSampler) {
  if (!commandBuffer.isValid() || !source.isValid() || !destination.isValid())
    return false;

  const bool withAlpha = alpha && alphaSampler && alpha->isValid();
  PhGpuPipeline *pipeline = ensurePipeline(withAlpha);
  if (!pipeline)
    return false;

  PhGpuColorTargetInfo target{};
  target.texture = &destination;
  // Cleared rather than loaded: cycling hands back a fresh allocation whose
  // contents are undefined, and the pass covers every pixel anyway -- so the
  // clear only has to be the cheap one.
  target.clear = true;
  target.clearColor = destination.clearColor();
  target.store = true;
  // The frame is re-resolved every video frame while the previous result may
  // still be sampled by a draw in flight.
  target.cycle = true;

  if (!commandBuffer.beginRenderPass(&target, 1))
    return false;

  commandBuffer.bindGraphicsPipeline(*pipeline);
  commandBuffer.bindFragmentSampler(0, source, sourceSampler);
  if (withAlpha)
    commandBuffer.bindFragmentSampler(1, *alpha, *alphaSampler);
  commandBuffer.draw(3);
  commandBuffer.endRenderPass();
  return true;
}
