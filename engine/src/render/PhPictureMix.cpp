#include "render/PhPictureMix.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "render/PhTexturePool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace {

using PhPictureMix::Blend;

enum Kind : uint8_t { Over, Add, Replace, Blurred, KindCount };

struct KindSource {
  const char *fragment;
  uint32_t samplers;
};
constexpr std::array<KindSource, KindCount> kSources = {{
    {"picture_mix", 2},
    {"picture_mix", 2},
    {"picture_blend", 3},
    {"picture_blur", 1},
}};

// Must match picture_mix.frag.hlsl's MixBlock.
struct MixBlock {
  int32_t how[4];
  float share[4];
};
// Must match picture_blur.frag.hlsl's BlurBlock.
struct BlurBlock {
  float along[4];
};

template <typename Block> PhByteArray bytesOf(const Block &block) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block));
}

struct PipelineKey {
  Kind kind;
  PhGpuTextureFormat format;
  PhGpuSampleCount samples;
  auto operator<=>(const PipelineKey &) const = default;
};

// Of the whole process, and dropped at device teardown, which it outlives.
struct Cache {
  std::mutex mutex;
  std::map<std::string, std::unique_ptr<PhGpuShader>> shaders;
  std::map<PipelineKey, std::unique_ptr<PhGpuPipeline>> pipelines;
  std::unique_ptr<PhGpuSampler> sampler;
  PhGpuServer *teardownServer = nullptr;
};

Cache &cache() {
  static Cache one;
  return one;
}

struct Tools {
  PhGpuPipeline *pipeline = nullptr;
  PhGpuSampler *sampler = nullptr;
};

PhGpuShader *shaderOf(Cache &all, PhGpuDevice &device, const KindSource &from) {
  auto &made = all.shaders[from.fragment];
  if (made)
    return made.get();
  auto shader = device.newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(std::string("exe://shader/") +
                                            from.fragment + ".frag.spv")) {
    PH_LOG_ERROR("PhPictureMix: failed to load {}", from.fragment);
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(from.samplers);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid())
    return nullptr;
  made = std::move(shader);
  return made.get();
}

// None of them when any is missing.
Tools toolsFor(const PipelineKey &key) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return {};
  PhGpuDevice &device = *server->device();
  Cache &all = cache();
  std::lock_guard lock(all.mutex);
  if (all.teardownServer != server) {
    all.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      Cache &all = cache();
      std::lock_guard lock(all.mutex);
      all.pipelines.clear();
      all.shaders.clear();
      all.sampler.reset();
      all.teardownServer = nullptr;
    });
  }
  if (!all.sampler) {
    auto sampler = device.newSampler();
    sampler->setMinFilter(PhGpuSamplerFilter::Linear);
    sampler->setMagFilter(PhGpuSamplerFilter::Linear);
    sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!sampler->create())
      return {};
    all.sampler = std::move(sampler);
  }
  auto &made = all.pipelines[key];
  if (!made) {
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shaderOf(all, device, kSources[key.kind]);
    if (!desc.shader)
      return {};
    desc.topology = PhGpuPrimitiveTopology::TriangleList;
    desc.colorAttachmentFormats = {key.format};
    desc.sampleCount = key.samples;
    desc.depthTestEnable = false;
    desc.depthWriteEnable = false;
    desc.blendEnable = key.kind == Over || key.kind == Add;
    desc.srcColorBlendFactor = PhGpuBlendFactor::One;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstColorBlendFactor = key.kind == Add
                                   ? PhGpuBlendFactor::One
                                   : PhGpuBlendFactor::OneMinusSrcAlpha;
    // An 8-bit alpha ends at 1. A float one would go past it, and take away
    // what the picture is then drawn over.
    desc.dstAlphaBlendFactor = phHoldsLinearLight(key.format)
                                   ? PhGpuBlendFactor::OneMinusSrcAlpha
                                   : desc.dstColorBlendFactor;
    auto pipeline = device.newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create()) {
      PH_LOG_ERROR("PhPictureMix: pipeline create failed");
      return {};
    }
    made = std::move(pipeline);
  }
  return {made.get(), all.sampler.get()};
}

// Over all of `target`, along one axis, or none with no sigma.
bool blurStep(PhGpuCommandBuffer &commands, PhGpuTexture &source,
              PhGpuTexture &target, int axis, float sigma) {
  const Tools tools =
      toolsFor({Blurred, target.format(), PhGpuSampleCount::Count1});
  if (!tools.pipeline)
    return false;
  PhGpuColorTargetInfo color;
  color.texture = &target;
  color.clearColor = target.clearColor();
  if (!commands.beginRenderPass(&color, 1))
    return false;
  commands.setViewport({0.0f, 0.0f, static_cast<float>(target.width()),
                        static_cast<float>(target.height())});
  commands.bindGraphicsPipeline(*tools.pipeline);
  commands.bindFragmentSampler(0, source, *tools.sampler);
  BlurBlock block{};
  if (sigma > 0.0f) {
    block.along[axis] =
        1.0f / static_cast<float>(axis == 0 ? source.width() : source.height());
    block.along[2] = sigma;
    block.along[3] = std::ceil(sigma * 3.0f);
  }
  commands.pushFragmentUniformData(0, bytesOf(block));
  commands.draw(3);
  commands.endRenderPass();
  return true;
}

} // namespace

bool PhPictureMix::readsUnder(Blend blend) {
  return blend != Blend::Normal && blend != Blend::Add;
}

bool PhPictureMix::draw(PhGpuCommandBuffer &commands, const Mix &mix,
                        PhGpuTextureFormat format, PhGpuSampleCount samples) {
  const bool reads = readsUnder(mix.blend);
  const bool cuts = mix.matteMode != Matte::None;
  if (!mix.picture || (reads && !mix.under) || (cuts && !mix.matte))
    return false;
  const Tools tools =
      toolsFor({reads ? Replace : (mix.blend == Blend::Add ? Kind::Add : Over),
                format, samples});
  if (!tools.pipeline)
    return false;
  commands.bindGraphicsPipeline(*tools.pipeline);
  commands.bindFragmentSampler(0, *mix.picture, *tools.sampler);
  commands.bindFragmentSampler(1, cuts ? *mix.matte : *mix.picture,
                               *tools.sampler);
  if (reads)
    commands.bindFragmentSampler(2, *mix.under, *tools.sampler);
  const MixBlock block{{static_cast<int32_t>(mix.matteMode),
                        static_cast<int32_t>(mix.blend),
                        phHoldsLinearLight(format) ? 1 : 0, 0},
                       {std::clamp(mix.opacity, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f}};
  commands.pushFragmentUniformData(0, bytesOf(block));
  commands.draw(3);
  return true;
}

// A wide one is worked out on a smaller picture: nobody sees it, and it costs
// no more the wider it is. The steps between are finer than 8 bits, or a wide
// one would come out in bands.
bool PhPictureMix::blur(PhGpuCommandBuffer &commands, PhGpuTexture &source,
                        PhGpuTexture &target, float sigma) {
  if (!std::isfinite(sigma) || sigma < 0.05f)
    return blurStep(commands, source, target, 0, 0.0f);
  constexpr PhGpuTextureFormat kBetween = PhGpuTextureFormat::RGBA16F;
  uint32_t width = source.width(), height = source.height();
  PhTexturePool::Taken held;
  PhGpuTexture *from = &source;
  const auto step = [&](int axis, float reach) {
    auto to = PhTexturePool::take(width, height, kBetween);
    if (!to || !blurStep(commands, *from, *to, axis, reach))
      return false;
    held = std::move(to);
    from = held.get();
    return true;
  };
  bool isSmaller = false;
  while (sigma > 4.0f && std::max(width, height) > 8) {
    width = std::max(1u, (width + 1) / 2);
    height = std::max(1u, (height + 1) / 2);
    sigma *= 0.5f;
    isSmaller = true;
    if (!step(0, 0.0f))
      return false;
  }
  // As wide as the picture itself: no more of it is there.
  sigma = std::min(sigma, 16.0f);
  if (!step(0, sigma))
    return false;
  if (!isSmaller)
    return blurStep(commands, *from, target, 1, sigma);
  return step(1, sigma) && blurStep(commands, *from, target, 0, 0.0f);
}
