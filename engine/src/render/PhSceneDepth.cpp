#include "render/PhSceneDepth.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"

#include <algorithm>
#include <array>
#include <mutex>
#include <utility>

namespace {

// For the whole process; dropped at device teardown, which it outlives.
struct MetresCache {
  std::mutex mutex;
  std::unique_ptr<PhGpuShader> shader, stretchShader;
  std::unique_ptr<PhGpuPipeline> pipeline, stretch;
  std::unique_ptr<PhGpuSampler> sampler;
  PhGpuServer *teardownServer = nullptr;
};

MetresCache &metresCache() {
  static MetresCache cache;
  return cache;
}

bool ensure(MetresCache &cache) {
  std::lock_guard lock(cache.mutex);
  if (cache.pipeline && cache.sampler)
    return true;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  PhGpuDevice &device = *server->device();
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      auto &dropped = metresCache();
      std::lock_guard dropping(dropped.mutex);
      dropped.pipeline.reset();
      dropped.stretch.reset();
      dropped.shader.reset();
      dropped.stretchShader.reset();
      dropped.sampler.reset();
      dropped.teardownServer = nullptr;
    });
  }

  auto shader = device.newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          "exe://shader/depth_metres.frag.spv")) {
    PH_LOG_ERROR("PhSceneDepth: failed to load the depth shaders");
    return false;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(1);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid())
    return false;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {PhGpuTextureFormat::R32F};
  auto pipeline = device.newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhSceneDepth: depth pipeline create failed");
    return false;
  }

  auto sampler = device.newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Nearest);
  sampler->setMagFilter(PhGpuSamplerFilter::Nearest);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return false;

  cache.shader = std::move(shader);
  cache.pipeline = std::move(pipeline);
  cache.sampler = std::move(sampler);
  return true;
}

// After ensure().
bool ensureStretch(MetresCache &cache) {
  std::lock_guard lock(cache.mutex);
  if (cache.stretch)
    return true;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  auto shader = server->device()->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          "exe://shader/depth_stretch.frag.spv")) {
    PH_LOG_ERROR("PhSceneDepth: failed to load the stretching shaders");
    return false;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(1);
  shader->setFragmentUniformBufferCount(0);
  if (!shader->create() || !shader->isValid())
    return false;
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {PhGpuTextureFormat::RGBA8};
  desc.blendEnable = true;
  desc.srcColorBlendFactor = desc.srcAlphaBlendFactor = PhGpuBlendFactor::Zero;
  desc.dstColorBlendFactor = desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = true;
  desc.depthCompareOp = PhGpuCompareOp::Always;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  auto pipeline = server->device()->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhSceneDepth: stretching pipeline create failed");
    return false;
  }
  cache.stretchShader = std::move(shader);
  cache.stretch = std::move(pipeline);
  return true;
}

// What depth_metres.frag.hlsl works a depth d out by: metres are
// (d * w - y) / (d * z - x). From the rows of the matrix alone, so any that
// ends in a projection will do, a lens's overscan included.
std::array<float, 4> metresFrom(const PhMatrix4f &viewProjection,
                                const PhVector3f &eye) {
  const Eigen::Matrix4f m = viewProjection.toEigen();
  const Eigen::Vector3f depth = m.row(2).head<3>();
  const Eigen::Vector3f along = m.row(3).head<3>();
  const float perspective = along.norm();
  if (perspective > 1e-6f) {
    const float a = depth.dot(along) / along.squaredNorm();
    return {a * perspective, a * m(3, 3) - m(2, 3), perspective, 0.0f};
  }
  const float scale = std::max(depth.norm(), 1e-12f);
  return {1.0f, -(m(2, 3) + depth.dot(eye.toEigen())) / scale, 0.0f,
          -1.0f / scale};
}

} // namespace

bool phDrawDepthMetres(PhGpuCommandBuffer &commands, PhGpuTexture &depth,
                       PhGpuTexture &target, const PhMatrix4f &viewProjection,
                       const PhVector3f &eye, const PhGpuScissor *area) {
  MetresCache &cache = metresCache();
  if (!ensure(cache))
    return false;
  PhGpuColorTargetInfo into;
  into.texture = &target;
  into.clear = !area;
  if (!commands.beginRenderPass(&into, 1))
    return false;
  PhGpuViewport viewport;
  viewport.w = static_cast<float>(depth.width());
  viewport.h = static_cast<float>(depth.height());
  commands.setViewport(viewport);
  commands.setScissor(area ? *area
                           : PhGpuScissor{0, 0, int32_t(depth.width()),
                                          int32_t(depth.height())});
  commands.bindGraphicsPipeline(*cache.pipeline);
  commands.bindFragmentSampler(0, depth, *cache.sampler);
  const auto toMetres = metresFrom(viewProjection, eye);
  commands.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(toMetres.data()),
                     sizeof(toMetres)));
  commands.draw(3);
  commands.endRenderPass();
  return true;
}

bool phStretchDepth(PhGpuCommandBuffer &commands, PhGpuTexture &depth) {
  MetresCache &cache = metresCache();
  if (!ensure(cache) || !ensureStretch(cache))
    return false;
  commands.bindGraphicsPipeline(*cache.stretch);
  commands.bindFragmentSampler(0, depth, *cache.sampler);
  commands.draw(3);
  return true;
}

PhSceneDepth::PhSceneDepth() = default;
PhSceneDepth::~PhSceneDepth() = default;

bool PhSceneDepth::take(PhGpuCommandBuffer &commands, PhGpuTexture &depth,
                        const PhMatrix4f &viewProjection, const PhVector3f &eye,
                        const PhGpuScissor *area) {
  // Only ever larger: views of several sizes take turns.
  const uint32_t width =
      std::max(depth.width(), _texture ? _texture->width() : 0);
  const uint32_t height =
      std::max(depth.height(), _texture ? _texture->height() : 0);
  if (!_texture || _texture->width() != width || _texture->height() != height) {
    _texture.reset();
    auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!server || !server->device())
      return false;
    auto made = server->device()->newTexture();
    made->setFormat(PhGpuTextureFormat::R32F);
    made->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
    made->setSize(width, height);
    if (!made->create())
      return false;
    _texture = std::move(made);
  }
  return phDrawDepthMetres(commands, depth, *_texture, viewProjection, eye,
                           area);
}

PhGpuSampler *PhSceneDepth::sampler() {
  MetresCache &cache = metresCache();
  return ensure(cache) ? cache.sampler.get() : nullptr;
}
