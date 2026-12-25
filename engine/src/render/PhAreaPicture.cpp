#include "render/PhAreaPicture.hpp"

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

namespace {

constexpr PhGpuTextureFormat kLightFormat = PhGpuTextureFormat::RGBA16F;

// Must match area_picture.frag.hlsl's AreaPictureBlock.
struct AreaPictureBlock {
  // xy: one source texel in uv, z: its level or whether it is round, w: signal
  // in
  float params[4];
};

enum Step { Take, Smooth, StepCount };

// For the whole process. Dropped at device teardown, which it outlives.
struct AreaPictureCache {
  std::mutex mutex;
  std::unique_ptr<PhGpuShader> shaders[StepCount];
  std::unique_ptr<PhGpuPipeline> pipelines[StepCount];
  PhGpuServer *teardownServer = nullptr;
};

AreaPictureCache &areaPictureCache() {
  static AreaPictureCache cache;
  return cache;
}

PhGpuPipeline *stepPipeline(Step step) {
  static constexpr const char *kPaths[StepCount] = {
      "exe://shader/area_picture_take.frag.spv",
      "exe://shader/area_picture_smooth.frag.spv"};
  auto &cache = areaPictureCache();
  std::lock_guard lock(cache.mutex);
  if (cache.pipelines[step])
    return cache.pipelines[step].get();
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  if (cache.teardownServer != gs) {
    cache.teardownServer = gs;
    gs->addDeviceTeardownHandler([] {
      auto &cache = areaPictureCache();
      std::lock_guard lock(cache.mutex);
      for (auto &pipeline : cache.pipelines)
        pipeline.reset();
      for (auto &shader : cache.shaders)
        shader.reset();
      cache.teardownServer = nullptr;
    });
  }

  auto shader = gs->device()->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(kPaths[step])) {
    PH_LOG_ERROR("PhAreaPicture: failed to load {}", kPaths[step]);
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(1);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid())
    return nullptr;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.colorAttachmentFormats = {kLightFormat};
  auto pipeline = gs->device()->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhAreaPicture: pipeline create failed");
    return nullptr;
  }
  cache.shaders[step] = std::move(shader);
  cache.pipelines[step] = std::move(pipeline);
  return cache.pipelines[step].get();
}

PhByteArray bytesOf(const AreaPictureBlock &block) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block));
}

} // namespace

struct PhAreaPicture::Impl {
  // The picture as light, as large as a tile, and all its mip levels.
  std::unique_ptr<PhGpuTexture> light;
  std::unique_ptr<PhGpuSampler> sampler;

  bool ensure(int size);
};

bool PhAreaPicture::Impl::ensure(int size) {
  const auto wanted = static_cast<uint32_t>(size);
  if (sampler && light && light->width() == wanted)
    return true;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;

  auto texture = gs->device()->newTexture();
  texture->setType(PhGpuTextureType::Texture2D);
  texture->setFormat(kLightFormat);
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  texture->setSize(wanted, wanted);
  texture->setMipLevels(Levels + 1);
  auto made = gs->device()->newSampler();
  made->setMinFilter(PhGpuSamplerFilter::Linear);
  made->setMagFilter(PhGpuSamplerFilter::Linear);
  made->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  made->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  made->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!texture->create() || !made->create()) {
    PH_LOG_ERROR("PhAreaPicture: texture create failed");
    return false;
  }
  light = std::move(texture);
  sampler = std::move(made);
  return true;
}

PhAreaPicture::PhAreaPicture() : _impl(std::make_unique<Impl>()) {}
PhAreaPicture::~PhAreaPicture() = default;

void PhAreaPicture::invalidate() {
  _impl->light.reset();
  _impl->sampler.reset();
}

bool PhAreaPicture::draw(PhGpuCommandBuffer &commandBuffer,
                         PhGpuTexture &picture, PhGpuTexture &atlas, int x,
                         int y, int size, bool round, bool clears) {
  PhGpuPipeline *const take = stepPipeline(Take);
  PhGpuPipeline *const smooth = stepPipeline(Smooth);
  if (!take || !smooth || !_impl->ensure(size))
    return false;

  PhGpuColorTargetInfo color;
  color.texture = _impl->light.get();
  color.clear = true;
  color.clearColor = _impl->light->clearColor();
  color.store = true;
  if (!commandBuffer.beginRenderPass(&color, 1, nullptr))
    return false;
  AreaPictureBlock block{};
  block.params[2] = round ? 1.0f : 0.0f;
  block.params[3] = phHoldsLinearLight(picture.format()) ? 0.0f : 1.0f;
  commandBuffer.bindGraphicsPipeline(*take);
  commandBuffer.bindFragmentSampler(0, picture, *_impl->sampler);
  commandBuffer.pushFragmentUniformData(0, bytesOf(block));
  commandBuffer.draw(3);
  commandBuffer.endRenderPass();
  commandBuffer.generateMipmaps(*_impl->light);

  color.texture = &atlas;
  color.clear = clears;
  color.clearColor = atlas.clearColor();
  if (!commandBuffer.beginRenderPass(&color, 1, nullptr))
    return false;
  commandBuffer.bindGraphicsPipeline(*smooth);
  commandBuffer.bindFragmentSampler(0, *_impl->light, *_impl->sampler);
  for (int level = 0; level < Levels; ++level) {
    const int edge = size >> (level + 1);
    PhGpuViewport viewport;
    viewport.x = static_cast<float>(level == 0 ? x : x + size / 2);
    viewport.y = static_cast<float>(level == 0 ? y : y + size / 2 - edge * 2);
    viewport.w = static_cast<float>(edge);
    viewport.h = static_cast<float>(edge);
    commandBuffer.setViewport(viewport);
    PhGpuScissor scissor;
    scissor.x = static_cast<int>(viewport.x);
    scissor.y = static_cast<int>(viewport.y);
    scissor.w = edge;
    scissor.h = edge;
    commandBuffer.setScissor(scissor);
    // The largest is as sharp as it can be.
    const float texel = level == 0 ? 0.0f : 1.0f / static_cast<float>(edge);
    block = {{texel, texel, static_cast<float>(level + 1), 0.0f}};
    commandBuffer.pushFragmentUniformData(0, bytesOf(block));
    commandBuffer.draw(3);
  }
  commandBuffer.endRenderPass();
  return true;
}
