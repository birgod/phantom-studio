#include "render/PhDepthOfField.hpp"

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
#include "render/PhPostProcessChain.hpp"
#include "render/PhSceneDepth.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr PhGpuTextureFormat kColor = PhPostProcessChain::HdrFormat;
constexpr PhGpuTextureFormat kSpread = PhGpuTextureFormat::RG16F;
// A tile looks this many of its neighbours far (depth_of_field.frag.hlsl).
constexpr int kReach = 2;
constexpr int kSmallestTile = 4;

// Must match depth_of_field.frag.hlsl's DepthOfFieldBlock.
struct Block {
  float lens[4] = {};
  int32_t sizes[4] = {};
  int32_t tiles[4] = {};
  float texel[4] = {};
};

enum Pass { Split, Tiles, Reach, Gather, Smooth, Mix, PassCount };

struct PassDesc {
  const char *shader;
  uint32_t samplers;
  std::vector<PhGpuTextureFormat> targets;
};

const PassDesc &describe(Pass pass) {
  static const PassDesc kPasses[PassCount] = {
      {"dof_split", 2, {kColor, kSpread}},
      {"dof_tiles", 1, {kSpread}},
      {"dof_reach", 1, {kSpread}},
      {"dof_gather", 3, {kColor, kSpread}},
      {"dof_smooth", 3, {kColor, kSpread}},
      {"dof_mix", 4, {kColor}}};
  return kPasses[pass];
}

// For the whole process. Dropped at device teardown, which it outlives.
struct Cache {
  std::mutex mutex;
  std::array<std::unique_ptr<PhGpuShader>, PassCount> shaders;
  std::array<std::unique_ptr<PhGpuPipeline>, PassCount> pipelines;
  std::unique_ptr<PhGpuSampler> sampler;
  PhGpuServer *teardownServer = nullptr;
};

Cache &sharedCache() {
  static Cache cache;
  return cache;
}

PhGpuDevice *gpuDevice() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server ? server->device() : nullptr;
}

// Everything the passes are drawn with, or false.
bool ensurePipelines() {
  Cache &cache = sharedCache();
  std::lock_guard lock(cache.mutex);
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  PhGpuDevice &device = *server->device();
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      Cache &dropped = sharedCache();
      std::lock_guard dropping(dropped.mutex);
      for (auto &pipeline : dropped.pipelines)
        pipeline.reset();
      for (auto &shader : dropped.shaders)
        shader.reset();
      dropped.sampler.reset();
      dropped.teardownServer = nullptr;
    });
  }

  if (!cache.sampler) {
    auto made = device.newSampler();
    made->setMinFilter(PhGpuSamplerFilter::Linear);
    made->setMagFilter(PhGpuSamplerFilter::Linear);
    made->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    made->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    made->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!made->create())
      return false;
    cache.sampler = std::move(made);
  }
  for (int i = 0; i < PassCount; ++i) {
    if (cache.pipelines[i])
      continue;
    const PassDesc &described = describe(static_cast<Pass>(i));
    auto shader = device.newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/fullscreen.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(std::string("exe://shader/") +
                                              described.shader + ".frag.spv")) {
      PH_LOG_ERROR("PhDepthOfField: failed to load {}", described.shader);
      return false;
    }
    shader->setVertexUniformBufferCount(0);
    shader->setFragmentSamplerCount(described.samplers);
    shader->setFragmentUniformBufferCount(1);
    if (!shader->create() || !shader->isValid())
      return false;
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shader.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleList;
    desc.colorAttachmentFormats = described.targets;
    auto pipeline = device.newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create()) {
      PH_LOG_ERROR("PhDepthOfField: pipeline create failed for {}",
                   described.shader);
      return false;
    }
    cache.shaders[i] = std::move(shader);
    cache.pipelines[i] = std::move(pipeline);
  }
  return true;
}

// Only ever larger: views of several sizes take turns.
bool ensure(std::unique_ptr<PhGpuTexture> &texture, PhGpuTextureFormat format,
            uint32_t width, uint32_t height) {
  if (texture && texture->width() >= width && texture->height() >= height)
    return true;
  if (texture) {
    width = std::max(width, texture->width());
    height = std::max(height, texture->height());
  }
  texture.reset();
  PhGpuDevice *device = gpuDevice();
  if (!device)
    return false;
  auto made = device->newTexture();
  made->setFormat(format);
  made->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  made->setSize(width, height);
  if (!made->create())
    return false;
  texture = std::move(made);
  return true;
}

} // namespace

struct PhDepthOfField::Impl {
  std::unique_ptr<PhGpuTexture> sharp; // the picture as it came
  // At half its size, drawn from one into the other and back.
  std::unique_ptr<PhGpuTexture> colors[2];
  std::unique_ptr<PhGpuTexture> spreads[2];
  std::unique_ptr<PhGpuTexture> tiles[2];
};

PhDepthOfField::PhDepthOfField() : _impl(std::make_unique<Impl>()) {}
PhDepthOfField::~PhDepthOfField() = default;

bool PhDepthOfField::render(PhGpuCommandBuffer &commands, PhGpuTexture &picture,
                            PhGpuTexture &metres, const PhFocus &focus) {
  // Less than this is not to be seen.
  if (focus.maxRadius < 0.5f || focus.farRadius <= 0.0f)
    return true;
  const int width = static_cast<int>(picture.width());
  const int height = static_cast<int>(picture.height());
  const int halfWidth = (width + 1) / 2, halfHeight = (height + 1) / 2;
  // Large enough that the furthest spread stays within reach.
  const int tile = std::max(
      kSmallestTile,
      static_cast<int>(std::ceil((focus.maxRadius * 0.5f + 0.5f) / kReach)));
  const int across = (halfWidth + tile - 1) / tile;
  const int down = (halfHeight + tile - 1) / tile;

  Impl &own = *_impl;
  if (width <= 0 || height <= 0 || !ensurePipelines() ||
      !ensure(own.sharp, kColor, width, height))
    return false;
  for (int i = 0; i < 2; ++i)
    if (!ensure(own.colors[i], kColor, halfWidth, halfHeight) ||
        !ensure(own.spreads[i], kSpread, halfWidth, halfHeight) ||
        !ensure(own.tiles[i], kSpread, across, down))
      return false;

  Block block;
  block.lens[0] = focus.metres;
  block.lens[1] = focus.farRadius;
  block.lens[2] = focus.maxRadius;
  block.sizes[0] = width;
  block.sizes[1] = height;
  block.sizes[2] = halfWidth;
  block.sizes[3] = halfHeight;
  block.tiles[0] = tile;
  block.tiles[1] = across;
  block.tiles[2] = down;
  block.texel[0] = 1.0f / static_cast<float>(own.colors[0]->width());
  block.texel[1] = 1.0f / static_cast<float>(own.colors[0]->height());
  const PhByteArray bytes(reinterpret_cast<const uint8_t *>(&block),
                          sizeof(block));

  Cache &cache = sharedCache();
  const auto draw = [&](Pass pass, std::initializer_list<PhGpuTexture *> from,
                        std::initializer_list<PhGpuTexture *> into, int w,
                        int h) {
    std::vector<PhGpuColorTargetInfo> targets;
    for (PhGpuTexture *texture : into) {
      PhGpuColorTargetInfo &target = targets.emplace_back();
      target.texture = texture;
      target.clear = false; // every pixel is drawn
    }
    if (!commands.beginRenderPass(targets.data(),
                                  static_cast<uint32_t>(targets.size())))
      return false;
    PhGpuViewport viewport;
    viewport.w = static_cast<float>(w);
    viewport.h = static_cast<float>(h);
    commands.setViewport(viewport);
    commands.setScissor(PhGpuScissor{0, 0, w, h});
    commands.bindGraphicsPipeline(*cache.pipelines[pass]);
    uint32_t slot = 0;
    for (PhGpuTexture *texture : from)
      // Distances are only read point by point, and not every GPU can blend
      // them.
      commands.bindFragmentSampler(slot++, *texture,
                                   texture == &metres ? *PhSceneDepth::sampler()
                                                      : *cache.sampler);
    commands.pushFragmentUniformData(0, bytes);
    commands.draw(3);
    commands.endRenderPass();
    return true;
  };

  if (!PhSceneDepth::sampler() ||
      !draw(Split, {&picture, &metres},
            {own.colors[0].get(), own.spreads[0].get()}, halfWidth,
            halfHeight) ||
      !draw(Tiles, {own.spreads[0].get()}, {own.tiles[0].get()}, across,
            down) ||
      !draw(Reach, {own.tiles[0].get()}, {own.tiles[1].get()}, across, down) ||
      !draw(Gather,
            {own.colors[0].get(), own.spreads[0].get(), own.tiles[1].get()},
            {own.colors[1].get(), own.spreads[1].get()}, halfWidth,
            halfHeight) ||
      !draw(Smooth,
            {own.colors[1].get(), own.spreads[1].get(), own.tiles[1].get()},
            {own.colors[0].get(), own.spreads[0].get()}, halfWidth, halfHeight))
    return false;
  commands.blitTexture(picture, *own.sharp, 0, 0, width, height, PhColor(), 0,
                       0, width, height, false);
  return draw(
      Mix,
      {own.colors[0].get(), own.spreads[0].get(), &metres, own.sharp.get()},
      {&picture}, width, height);
}
