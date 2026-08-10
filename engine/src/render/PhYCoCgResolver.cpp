#include "PhYCoCgResolver.hpp"
#include "PhColor.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhLog.hpp"

namespace {

// One pipeline for the whole process: the pass has no per-caller state, so a
// second Hap Q texture has nothing of its own to build. Dropped at device
// teardown, since the cache outlives the device it belongs to.
struct ResolveCache {
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuPipeline> pipeline;
  PhGpuServer *teardownServer = nullptr;
};

ResolveCache &resolveCache() {
  static ResolveCache cache;
  return cache;
}

PhGpuPipeline *ensurePipeline() {
  auto &cache = resolveCache();
  if (cache.pipeline && cache.pipeline->isValid())
    return cache.pipeline.get();

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;
  auto *device = gs->getDevice();

  if (cache.teardownServer != gs) {
    cache.teardownServer = gs;
    gs->addDeviceTeardownHandler([] {
      auto &cache = resolveCache();
      cache.pipeline.reset();
      cache.shader.reset();
      cache.teardownServer = nullptr;
    });
  }

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          "exe://shader/ycocg_resolve.frag.spv")) {
    PH_LOG_ERROR("PhYCoCgResolver: failed to load shaders");
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(1);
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

  cache.shader = std::move(shader);
  cache.pipeline = std::move(pipeline);
  return cache.pipeline.get();
}

} // namespace

bool PhYCoCgResolver::resolve(PhGpuCommandBuffer &commandBuffer,
                              PhGpuTexture &source, PhGpuSampler &sourceSampler,
                              PhGpuTexture &destination) {
  if (!commandBuffer.isValid() || !source.isValid() || !destination.isValid())
    return false;

  PhGpuPipeline *pipeline = ensurePipeline();
  if (!pipeline)
    return false;

  PhGpuColorTargetInfo target{};
  target.texture = &destination;
  // Cleared rather than loaded: cycling hands back a fresh allocation whose
  // contents are undefined, and the pass covers every pixel anyway.
  target.clear = true;
  target.clearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  target.store = true;
  // The frame is re-resolved every video frame while the previous result may
  // still be sampled by a draw in flight.
  target.cycle = true;

  if (!commandBuffer.beginRenderPass(&target, 1))
    return false;

  commandBuffer.bindGraphicsPipeline(*pipeline);
  commandBuffer.bindFragmentSampler(0, source, sourceSampler);
  commandBuffer.draw(3);
  commandBuffer.endRenderPass();
  return true;
}
