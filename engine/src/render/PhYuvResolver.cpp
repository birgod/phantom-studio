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

// The two passes: what each samples, and the shader that does it.
enum class Kind { Nv12, Uyvy };
constexpr int kKinds = 2;

// Cached for the whole process, as PhYCoCgResolver does: the pass has no
// per-caller state. Dropped at device teardown, since the cache outlives the
// device it belongs to.
struct ResolveCache {
  struct Pass {
    std::unique_ptr<PhGpuShader> shader;
    std::unique_ptr<PhGpuPipeline> pipeline;
  } passes[kKinds];
  PhGpuServer *teardownServer = nullptr;
};

ResolveCache &resolveCache() {
  static ResolveCache cache;
  return cache;
}

PhGpuPipeline *ensurePipeline(Kind kind) {
  auto &cache = resolveCache();
  auto &pass = cache.passes[static_cast<int>(kind)];
  if (pass.pipeline && pass.pipeline->isValid())
    return pass.pipeline.get();

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;
  auto *device = gs->getDevice();

  if (cache.teardownServer != gs) {
    cache.teardownServer = gs;
    gs->addDeviceTeardownHandler([] {
      auto &cache = resolveCache();
      for (auto &pass : cache.passes) {
        pass.pipeline.reset();
        pass.shader.reset();
      }
      cache.teardownServer = nullptr;
    });
  }

  const bool uyvy = kind == Kind::Uyvy;
  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          uyvy ? "exe://shader/uyvy_resolve.frag.spv"
               : "exe://shader/nv12_resolve.frag.spv")) {
    PH_LOG_ERROR("PhYuvResolver: failed to load shaders");
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(uyvy ? 1 : 2);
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

  pass.shader = std::move(shader);
  pass.pipeline = std::move(pipeline);
  return pass.pipeline.get();
}

// Matches the shaders' YuvBlock.
struct YuvBlock {
  float toR[4];
  float toG[4];
  float toB[4];
  float range[4];
  float size[4];
};

YuvBlock makeBlock(const PhYuvEncoding &encoding, const PhGpuTexture &picture) {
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
  block.size[0] = static_cast<float>(picture.width());
  block.size[1] = static_cast<float>(picture.height());
  return block;
}

// Opens the pass into `destination`; the caller binds its sources and draws.
bool beginResolve(PhGpuCommandBuffer &commandBuffer, Kind kind,
                  const PhYuvEncoding &encoding, PhGpuTexture &destination) {
  PhGpuPipeline *pipeline = ensurePipeline(kind);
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

  const YuvBlock block = makeBlock(encoding, destination);
  commandBuffer.bindGraphicsPipeline(*pipeline);
  commandBuffer.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
  return true;
}

void endResolve(PhGpuCommandBuffer &commandBuffer) {
  commandBuffer.draw(3);
  commandBuffer.endRenderPass();
}

} // namespace

bool PhYuvResolver::resolve(PhGpuCommandBuffer &commandBuffer,
                            PhGpuTexture &luma, PhGpuSampler &lumaSampler,
                            PhGpuTexture &chroma, PhGpuSampler &chromaSampler,
                            const PhYuvEncoding &encoding,
                            PhGpuTexture &destination) {
  if (!commandBuffer.isValid() || !luma.isValid() || !chroma.isValid() ||
      !destination.isValid() ||
      !beginResolve(commandBuffer, Kind::Nv12, encoding, destination))
    return false;
  commandBuffer.bindFragmentSampler(0, luma, lumaSampler);
  commandBuffer.bindFragmentSampler(1, chroma, chromaSampler);
  endResolve(commandBuffer);
  return true;
}

bool PhYuvResolver::resolveUyvy(PhGpuCommandBuffer &commandBuffer,
                                PhGpuTexture &pairs, PhGpuSampler &sampler,
                                const PhYuvEncoding &encoding,
                                PhGpuTexture &destination) {
  if (!commandBuffer.isValid() || !pairs.isValid() || !destination.isValid() ||
      !beginResolve(commandBuffer, Kind::Uyvy, encoding, destination))
    return false;
  commandBuffer.bindFragmentSampler(0, pairs, sampler);
  endResolve(commandBuffer);
  return true;
}
