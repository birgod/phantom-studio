#include "render/PhParticleShadows.hpp"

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
#include "render/PhParticleSystem.hpp"

#include <array>
#include <mutex>

namespace {

// For the whole process. Dropped at device teardown, which it outlives.
struct Cache {
  std::mutex mutex;
  // How much, and from where to where.
  std::array<std::unique_ptr<PhGpuShader>, 2> shaders;
  std::array<std::unique_ptr<PhGpuPipeline>, 2> pipelines;
  std::unique_ptr<PhGpuSampler> sampler;
  PhGpuServer *teardownServer = nullptr;
};

Cache &cache() {
  static Cache cache;
  return cache;
}

PhGpuServer *serverOfDevice() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server && server->device() ? server : nullptr;
}

// Call with the cache's mutex held.
bool ensure(Cache &made) {
  if (made.sampler)
    return true;
  PhGpuServer *const server = serverOfDevice();
  if (!server)
    return false;
  if (made.teardownServer != server) {
    made.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      Cache &made = cache();
      std::lock_guard lock(made.mutex);
      made.pipelines = {};
      made.shaders = {};
      made.sampler.reset();
      made.teardownServer = nullptr;
    });
  }
  PhGpuDevice &device = *server->device();
  // Pixel by pixel: such large numbers are not filtered everywhere.
  auto sampler = device.newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Nearest);
  sampler->setMagFilter(PhGpuSamplerFilter::Nearest);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return false;
  constexpr const char *kPaths[] = {
      "exe://shader/particle_shadow_put.frag.spv",
      "exe://shader/particle_shadow_put_ends.frag.spv"};
  for (size_t i = 0; i < made.pipelines.size(); ++i) {
    auto shader = device.newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/fullscreen.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(kPaths[i])) {
      PH_LOG_ERROR("PhParticleShadows: failed to load {}", kPaths[i]);
      return false;
    }
    shader->setVertexUniformBufferCount(0);
    shader->setFragmentSamplerCount(1);
    shader->setFragmentUniformBufferCount(0);
    if (!shader->create() || !shader->isValid())
      return false;
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shader.get();
    desc.colorAttachmentFormats = {PhGpuTextureFormat::RGBA16F};
    auto pipeline = device.newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create()) {
      PH_LOG_ERROR("PhParticleShadows: pipeline create failed");
      return false;
    }
    made.shaders[i] = std::move(shader);
    made.pipelines[i] = std::move(pipeline);
  }
  made.sampler = std::move(sampler);
  return true;
}

} // namespace

struct PhParticleShadows::Impl {
  std::unique_ptr<PhGpuTexture> ends;
  std::unique_ptr<PhGpuTexture> sums;
};

PhParticleShadows::PhParticleShadows() : _impl(std::make_unique<Impl>()) {}
PhParticleShadows::~PhParticleShadows() = default;

void PhParticleShadows::invalidate() {
  _impl->ends.reset();
  _impl->sums.reset();
}

bool PhParticleShadows::gather(
    PhGpuCommandBuffer &commands, int size,
    const std::function<void(PhGpuCommandBuffer &, PhGpuTexture *ends)> &draw) {
  PhGpuServer *const server = serverOfDevice();
  if (!server || size <= 0)
    return false;
  const auto edge = static_cast<uint32_t>(size);
  const auto pass = [&](std::unique_ptr<PhGpuTexture> &into,
                        const PhColor &empty, PhGpuTexture *ends) {
    if (!into || into->width() != edge) {
      auto texture = server->device()->newTexture();
      texture->setType(PhGpuTextureType::Texture2D);
      texture->setFormat(PhParticleSystem::ShadowFormat);
      texture->setUsage(PhGpuTextureUsage::ColorTarget |
                        PhGpuTextureUsage::Sampler);
      texture->setSize(edge, edge);
      texture->setClearColor(empty);
      if (!texture->create()) {
        PH_LOG_ERROR("PhParticleShadows: texture create failed");
        return false;
      }
      into = std::move(texture);
    }
    PhGpuColorTargetInfo color;
    color.texture = into.get();
    color.clearColor = empty;
    color.clear = true;
    color.store = true;
    if (!commands.beginRenderPass(&color, 1, nullptr))
      return false;
    draw(commands, ends);
    commands.endRenderPass();
    return true;
  };
  // Less than any of them.
  constexpr float kNone = -1e30f;
  return pass(_impl->ends, PhColor(kNone, kNone, kNone, kNone), nullptr) &&
         pass(_impl->sums, PhColor::Transparent, _impl->ends.get());
}

bool PhParticleShadows::put(PhGpuCommandBuffer &commands, PhGpuTexture &into,
                            const PhGpuScissor &parts, const PhGpuScissor &ends,
                            bool clears) {
  Cache &made = cache();
  std::lock_guard lock(made.mutex);
  if (!_impl->sums || !_impl->ends || !ensure(made))
    return false;
  PhGpuColorTargetInfo color;
  color.texture = &into;
  color.clearColor = PhColor::Transparent;
  color.clear = clears;
  color.store = true;
  if (!commands.beginRenderPass(&color, 1, nullptr))
    return false;
  const auto draw = [&](PhGpuPipeline &pipeline, PhGpuTexture &from,
                        const PhGpuScissor &to) {
    PhGpuViewport viewport;
    viewport.x = static_cast<float>(to.x);
    viewport.y = static_cast<float>(to.y);
    viewport.w = static_cast<float>(to.w);
    viewport.h = static_cast<float>(to.h);
    commands.setViewport(viewport);
    commands.setScissor(to);
    commands.bindGraphicsPipeline(pipeline);
    commands.bindFragmentSampler(0, from, *made.sampler);
    commands.draw(3);
  };
  draw(*made.pipelines[0], *_impl->sums, parts);
  draw(*made.pipelines[1], *_impl->ends, ends);
  commands.endRenderPass();
  return true;
}
