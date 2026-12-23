#include "render/PhScreenPasses.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "render/PhSceneDepth.hpp"

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>

struct PhScreenPasses::Impl {
  const char *owner;
  std::vector<Pass> passes;
  std::mutex mutex;
  std::vector<std::unique_ptr<PhGpuShader>> shaders;
  std::vector<std::unique_ptr<PhGpuPipeline>> pipelines;
  std::unique_ptr<PhGpuSampler> sampler;
  PhGpuServer *teardownServer = nullptr;
};

PhScreenPasses::PhScreenPasses(const char *owner, std::vector<Pass> passes)
    : _impl(std::make_unique<Impl>()) {
  _impl->owner = owner;
  _impl->passes = std::move(passes);
  _impl->shaders.resize(_impl->passes.size());
  _impl->pipelines.resize(_impl->passes.size());
}

PhScreenPasses::~PhScreenPasses() = default;

bool PhScreenPasses::prepare() {
  Impl &own = *_impl;
  std::lock_guard lock(own.mutex);
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  PhGpuDevice &device = *server->device();
  if (own.teardownServer != server) {
    own.teardownServer = server;
    server->addDeviceTeardownHandler([&own] {
      std::lock_guard dropping(own.mutex);
      for (auto &pipeline : own.pipelines)
        pipeline.reset();
      for (auto &shader : own.shaders)
        shader.reset();
      own.sampler.reset();
      own.teardownServer = nullptr;
    });
  }

  if (!own.sampler) {
    auto made = device.newSampler();
    made->setMinFilter(PhGpuSamplerFilter::Linear);
    made->setMagFilter(PhGpuSamplerFilter::Linear);
    made->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    made->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    made->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!made->create())
      return false;
    own.sampler = std::move(made);
  }
  for (size_t i = 0; i < own.passes.size(); ++i) {
    if (own.pipelines[i])
      continue;
    const Pass &pass = own.passes[i];
    auto shader = device.newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/fullscreen.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(std::string("exe://shader/") +
                                              pass.shader + ".frag.spv")) {
      PH_LOG_ERROR("{}: failed to load {}", own.owner, pass.shader);
      return false;
    }
    shader->setVertexUniformBufferCount(0);
    shader->setFragmentSamplerCount(pass.samplers);
    shader->setFragmentUniformBufferCount(1);
    if (!shader->create() || !shader->isValid())
      return false;
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shader.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleList;
    desc.colorAttachmentFormats = pass.targets;
    auto pipeline = device.newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create()) {
      PH_LOG_ERROR("{}: pipeline create failed for {}", own.owner, pass.shader);
      return false;
    }
    own.shaders[i] = std::move(shader);
    own.pipelines[i] = std::move(pipeline);
  }
  return PhSceneDepth::sampler() != nullptr;
}

bool PhScreenPasses::draw(PhGpuCommandBuffer &commands, size_t pass,
                          std::initializer_list<PhGpuTexture *> from,
                          std::initializer_list<PhGpuTexture *> into, int width,
                          int height, const PhByteArray &uniforms) {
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
  viewport.w = static_cast<float>(width);
  viewport.h = static_cast<float>(height);
  commands.setViewport(viewport);
  commands.setScissor(PhGpuScissor{0, 0, width, height});
  commands.bindGraphicsPipeline(*_impl->pipelines[pass]);
  uint32_t slot = 0;
  for (PhGpuTexture *texture : from)
    // Not every GPU can blend distances.
    commands.bindFragmentSampler(slot++, *texture,
                                 texture->format() == PhGpuTextureFormat::R32F
                                     ? *PhSceneDepth::sampler()
                                     : *_impl->sampler);
  commands.pushFragmentUniformData(0, uniforms);
  commands.draw(3);
  commands.endRenderPass();
  return true;
}

bool PhScreenPasses::ensure(std::unique_ptr<PhGpuTexture> &texture,
                            PhGpuTextureFormat format, uint32_t width,
                            uint32_t height) {
  if (texture && texture->width() >= width && texture->height() >= height)
    return true;
  if (texture) {
    width = std::max(width, texture->width());
    height = std::max(height, texture->height());
  }
  texture.reset();
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  auto made = server->device()->newTexture();
  made->setFormat(format);
  made->setUsage((format == PhGpuTextureFormat::D32F
                      ? PhGpuTextureUsage::DepthStencilTarget
                      : PhGpuTextureUsage::ColorTarget) |
                 PhGpuTextureUsage::Sampler);
  made->setSize(width, height);
  if (!made->create())
    return false;
  texture = std::move(made);
  return true;
}
