#include "render/PhPremultipliedBlit.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"

namespace {

// Cached for the whole process: the pass has no per-caller state. Dropped at
// device teardown, since the cache outlives the device it belongs to.
struct BlitCache {
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuPipeline> pipeline;
  PhGpuServer *teardownServer = nullptr;
};

BlitCache &blitCache() {
  static BlitCache cache;
  return cache;
}

PhGpuPipeline *ensurePipeline() {
  auto &cache = blitCache();
  if (cache.pipeline && cache.pipeline->isValid())
    return cache.pipeline.get();

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  auto *device = gs->device();

  if (cache.teardownServer != gs) {
    cache.teardownServer = gs;
    gs->addDeviceTeardownHandler([] {
      auto &cache = blitCache();
      cache.pipeline.reset();
      cache.shader.reset();
      cache.teardownServer = nullptr;
    });
  }

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          "exe://shader/premultiply.frag.spv")) {
    PH_LOG_ERROR("PhPremultipliedBlit: failed to load shaders");
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(1);
  shader->setFragmentUniformBufferCount(1);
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
    PH_LOG_ERROR("PhPremultipliedBlit: pipeline create failed");
    return nullptr;
  }

  cache.shader = std::move(shader);
  cache.pipeline = std::move(pipeline);
  return cache.pipeline.get();
}

} // namespace

bool PhPremultipliedBlit::draw(PhGpuCommandBuffer &commandBuffer,
                               PhGpuTexture &source,
                               PhGpuSampler &sourceSampler,
                               PhGpuTexture &destination) {
  if (!commandBuffer.isValid() || !source.isValid() || !destination.isValid())
    return false;

  PhGpuPipeline *pipeline = ensurePipeline();
  if (!pipeline)
    return false;

  PhGpuColorTargetInfo target{};
  target.texture = &destination;
  // The pass covers every pixel, so the clear only has to be the cheap one.
  target.clear = true;
  target.clearColor = destination.clearColor();
  target.store = true;

  if (!commandBuffer.beginRenderPass(&target, 1))
    return false;

  commandBuffer.bindGraphicsPipeline(*pipeline);
  commandBuffer.bindFragmentSampler(0, source, sourceSampler);
  // Must match premultiply.frag.hlsl's PremultiplyBlock.
  const int32_t block[4] = {phHoldsLinearLight(source.format()) ? 1 : 0,
                            phIsFinerThan8Bits(source.format()) ? 1 : 0, 0, 0};
  commandBuffer.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(block), sizeof(block)));
  commandBuffer.draw(3);
  commandBuffer.endRenderPass();
  return true;
}
