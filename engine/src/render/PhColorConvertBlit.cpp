#include "render/PhColorConvertBlit.hpp"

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

#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

namespace {

// Must match color_convert.frag.hlsl's ConvertBlock.
struct ConvertBlock {
  // x: source linear, y: target linear, z: straight alpha out
  int32_t colorSpaces[4];
};

// Cached for the whole process, a pipeline per target format. Dropped at
// device teardown, since the cache outlives the device it belongs to.
struct ConvertCache {
  std::mutex mutex;
  std::unique_ptr<PhGpuShader> shader;
  std::vector<std::pair<PhGpuTextureFormat, std::unique_ptr<PhGpuPipeline>>>
      pipelines;
  PhGpuServer *teardownServer = nullptr;
};

ConvertCache &convertCache() {
  static ConvertCache cache;
  return cache;
}

PhGpuPipeline *ensurePipeline(PhGpuTextureFormat format) {
  auto &cache = convertCache();
  std::lock_guard lock(cache.mutex);
  for (const auto &[built, pipeline] : cache.pipelines)
    if (built == format && pipeline && pipeline->isValid())
      return pipeline.get();

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  auto *device = gs->device();

  if (cache.teardownServer != gs) {
    cache.teardownServer = gs;
    gs->addDeviceTeardownHandler([] {
      auto &cache = convertCache();
      std::lock_guard lock(cache.mutex);
      cache.pipelines.clear();
      cache.shader.reset();
      cache.teardownServer = nullptr;
    });
  }

  if (!cache.shader) {
    auto shader = device->newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/fullscreen.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(
            "exe://shader/color_convert.frag.spv")) {
      PH_LOG_ERROR("PhColorConvertBlit: failed to load shaders");
      return nullptr;
    }
    shader->setVertexUniformBufferCount(0);
    shader->setFragmentSamplerCount(1);
    shader->setFragmentUniformBufferCount(1);
    if (!shader->create() || !shader->isValid())
      return nullptr;
    cache.shader = std::move(shader);
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = cache.shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {format};
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhColorConvertBlit: pipeline create failed");
    return nullptr;
  }
  cache.pipelines.emplace_back(format, std::move(pipeline));
  return cache.pipelines.back().second.get();
}

} // namespace

bool PhColorConvertBlit::draw(PhGpuCommandBuffer &commandBuffer,
                              PhGpuTexture &source, PhGpuSampler &sourceSampler,
                              PhGpuTexture &destination, bool straight) {
  if (!commandBuffer.isValid() || !source.isValid() || !destination.isValid())
    return false;

  PhGpuPipeline *pipeline = ensurePipeline(destination.format());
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

  commandBuffer.setViewport({0.0f, 0.0f,
                             static_cast<float>(destination.width()),
                             static_cast<float>(destination.height())});
  commandBuffer.bindGraphicsPipeline(*pipeline);
  commandBuffer.bindFragmentSampler(0, source, sourceSampler);
  const bool dithers = phIsFinerThan8Bits(source.format()) &&
                       !phIsFinerThan8Bits(destination.format());
  const ConvertBlock block{{phHoldsLinearLight(source.format()) ? 1 : 0,
                            phHoldsLinearLight(destination.format()) ? 1 : 0,
                            straight ? 1 : 0, dithers ? 1 : 0}};
  commandBuffer.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
  commandBuffer.draw(3);
  commandBuffer.endRenderPass();
  return true;
}

std::unique_ptr<PhGpuSampler> PhColorConvertBlit::newSampler() {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  auto sampler = gs->device()->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Linear);
  sampler->setMagFilter(PhGpuSamplerFilter::Linear);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return nullptr;
  return sampler;
}
