#include "render/PhYuvResolver.hpp"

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

// Cached for the whole process, as PhYCoCgResolver does: the pass has no
// per-caller state. Dropped at device teardown, since the cache outlives the
// device it belongs to.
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

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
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
          "exe://shader/nv12_resolve.frag.spv")) {
    PH_LOG_ERROR("PhYuvResolver: failed to load shaders");
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(2);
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
    PH_LOG_ERROR("PhYuvResolver: pipeline create failed");
    return nullptr;
  }

  cache.shader = std::move(shader);
  cache.pipeline = std::move(pipeline);
  return cache.pipeline.get();
}

// Matches the shader's YuvBlock.
struct YuvBlock {
  float toR[4];
  float toG[4];
  float toB[4];
  float range[4];
};

YuvBlock makeBlock(const PhYuvEncoding &encoding) {
  // Luma weights of red and blue; green's is what is left.
  float kr = 0.2126f, kb = 0.0722f; // BT.709
  if (encoding.matrix == PhYuvMatrix::BT601)
    kr = 0.299f, kb = 0.114f;
  else if (encoding.matrix == PhYuvMatrix::BT2020)
    kr = 0.2627f, kb = 0.0593f;
  const float kg = 1.0f - kr - kb;

  YuvBlock block{};
  // R = Y + 2(1-kr) Cr, B = Y + 2(1-kb) Cb, and G from the luma equation.
  block.toR[0] = 1.0f;
  block.toR[1] = 0.0f;
  block.toR[2] = 2.0f * (1.0f - kr);
  block.toG[0] = 1.0f;
  block.toG[1] = -2.0f * kb * (1.0f - kb) / kg;
  block.toG[2] = -2.0f * kr * (1.0f - kr) / kg;
  block.toB[0] = 1.0f;
  block.toB[1] = 2.0f * (1.0f - kb);
  block.toB[2] = 0.0f;

  if (encoding.fullRange) {
    block.range[0] = 0.0f;
    block.range[1] = 1.0f;
    block.range[2] = 1.0f;
  } else {
    // Video range: luma 16-235, chroma 16-240 (224 steps around 128).
    block.range[0] = 16.0f / 255.0f;
    block.range[1] = 255.0f / 219.0f;
    block.range[2] = 255.0f / 224.0f;
  }
  return block;
}

} // namespace

bool PhYuvResolver::resolve(PhGpuCommandBuffer &commandBuffer,
                            PhGpuTexture &luma, PhGpuSampler &lumaSampler,
                            PhGpuTexture &chroma, PhGpuSampler &chromaSampler,
                            const PhYuvEncoding &encoding,
                            PhGpuTexture &destination) {
  if (!commandBuffer.isValid() || !luma.isValid() || !chroma.isValid() ||
      !destination.isValid())
    return false;

  PhGpuPipeline *pipeline = ensurePipeline();
  if (!pipeline)
    return false;

  PhGpuColorTargetInfo target{};
  target.texture = &destination;
  // Cleared rather than loaded: the pass covers every pixel, and cycling hands
  // back a fresh allocation whose contents are undefined anyway.
  target.clear = true;
  target.clearColor = destination.clearColor();
  target.store = true;
  // Re-resolved every video frame while the previous result may still be
  // sampled by a draw in flight.
  target.cycle = true;

  if (!commandBuffer.beginRenderPass(&target, 1))
    return false;

  const YuvBlock block = makeBlock(encoding);
  commandBuffer.bindGraphicsPipeline(*pipeline);
  commandBuffer.bindFragmentSampler(0, luma, lumaSampler);
  commandBuffer.bindFragmentSampler(1, chroma, chromaSampler);
  commandBuffer.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
  commandBuffer.draw(3);
  commandBuffer.endRenderPass();
  return true;
}
