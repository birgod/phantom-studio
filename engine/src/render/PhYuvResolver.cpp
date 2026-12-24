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

#include <algorithm>
#include <cmath>

namespace {

// The passes: what each samples, and the shader that does it. P010 is NV12's
// pass on 16-bit textures.
enum class Kind { Nv12, Uyvy, V210, Rgb };
constexpr int kKinds = 4;

const char *shaderOf(Kind kind) {
  switch (kind) {
  case Kind::Uyvy:
    return "exe://shader/uyvy_resolve.frag.spv";
  case Kind::V210:
    return "exe://shader/v210_resolve.frag.spv";
  case Kind::Rgb:
    return "exe://shader/rgb_resolve.frag.spv";
  case Kind::Nv12:
    break;
  }
  return "exe://shader/nv12_resolve.frag.spv";
}

// The picture's own textures; the light curve's comes after them.
int planesOf(Kind kind) { return kind == Kind::Nv12 ? 2 : 1; }

// How the samples read in the shader: `bits` deep, each code read as
// code * unit (8-bit textures: 1/255; P010's 16-bit: 64/65535, the ten bits
// being at the top; v210, unpacked by hand: 1/1023).
struct Samples {
  int bits;
  double unit;
};

// What a pass may draw into: SDR or linear light.
constexpr PhGpuTextureFormat kTargets[] = {PhGpuTextureFormat::RGBA8,
                                           PhGpuTextureFormat::RGBA16F};
constexpr int kTargetCount = 2;

int targetIndex(PhGpuTextureFormat format) {
  for (int i = 0; i < kTargetCount; ++i)
    if (kTargets[i] == format)
      return i;
  return -1;
}

// Cached for the whole process, as PhYCoCgResolver does: the pass has no
// per-caller state. Dropped at device teardown, since the cache outlives the
// device it belongs to.
struct ResolveCache {
  struct Pass {
    std::unique_ptr<PhGpuShader> shader;
    std::unique_ptr<PhGpuPipeline> pipelines[kTargetCount];
  } passes[kKinds];
  PhGpuServer *teardownServer = nullptr;
};

ResolveCache &resolveCache() {
  static ResolveCache cache;
  return cache;
}

PhGpuPipeline *ensurePipeline(Kind kind, PhGpuTextureFormat targetFormat) {
  const int target = targetIndex(targetFormat);
  if (target < 0) {
    PH_LOG_ERROR("PhYuvResolver: cannot draw into texture format {}",
                 static_cast<int>(targetFormat));
    return nullptr;
  }
  auto &cache = resolveCache();
  auto &pass = cache.passes[static_cast<int>(kind)];
  if (pass.pipelines[target] && pass.pipelines[target]->isValid())
    return pass.pipelines[target].get();

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  auto *device = gs->device();

  if (cache.teardownServer != gs) {
    cache.teardownServer = gs;
    gs->addDeviceTeardownHandler([] {
      auto &cache = resolveCache();
      for (auto &pass : cache.passes) {
        for (auto &pipeline : pass.pipelines)
          pipeline.reset();
        pass.shader.reset();
      }
      cache.teardownServer = nullptr;
    });
  }

  if (!pass.shader || !pass.shader->isValid()) {
    auto shader = device->newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/fullscreen.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(shaderOf(kind))) {
      PH_LOG_ERROR("PhYuvResolver: failed to load shaders");
      return nullptr;
    }
    shader->setVertexUniformBufferCount(0);
    shader->setFragmentSamplerCount(planesOf(kind) + 1);
    shader->setFragmentUniformBufferCount(1);
    if (!shader->create() || !shader->isValid())
      return nullptr;
    pass.shader = std::move(shader);
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = pass.shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {targetFormat};
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhYuvResolver: pipeline create failed");
    return nullptr;
  }
  pass.pipelines[target] = std::move(pipeline);
  return pass.pipelines[target].get();
}

// Matches the shaders' YuvBlock (yuv_resolve.hlsli).
struct YuvBlock {
  float toR[4];
  float toG[4];
  float toB[4];
  float range[4];
  float size[4];
  float color[4];
  float curve[4];
  float toLight[3][4];
};

YuvBlock makeBlock(const PhYuvEncoding &encoding, const PhColorSpace &space,
                   const Samples &samples, const PhGpuTexture &picture,
                   const PhLightCurveTexture *light) {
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

  // In codes of the samples' depth, then in the units they are read in.
  const double step = std::ldexp(1.0, samples.bits - 8); // codes per 8-bit step
  const double unit = samples.unit;
  if (encoding.fullRange) {
    const double top = std::ldexp(1.0, samples.bits) - 1.0;
    block.range[0] = 0.0f;
    block.range[1] = static_cast<float>(1.0 / (top * unit));
    block.range[2] = block.range[1];
  } else {
    // Video range: luma 16-235, chroma 16-240 (224 steps around 128), in
    // 8-bit terms.
    block.range[0] = static_cast<float>(16.0 * step * unit);
    block.range[1] = static_cast<float>(1.0 / (219.0 * step * unit));
    block.range[2] = static_cast<float>(1.0 / (224.0 * step * unit));
  }
  // Chroma is stored around a midpoint.
  block.range[3] = static_cast<float>(128.0 * step * unit);
  block.size[0] = static_cast<float>(picture.width());
  block.size[1] = static_cast<float>(picture.height());
  block.color[0] = static_cast<float>(space.transfer);
  block.color[1] = static_cast<float>(space.primaries);
  block.color[2] =
      picture.format() == PhGpuTextureFormat::RGBA16F ? 1.0f : 0.0f;
  if (light) {
    block.curve[0] = static_cast<float>(light->entries.width());
    for (size_t row = 0; row < 3; ++row)
      std::ranges::copy(light->curve.toLight[row], block.toLight[row]);
  }
  return block;
}

// Opens the pass into `destination`; the caller binds its sources and draws.
// `picture` and `sampler`, the first of them, stand in for a light curve where
// there is none: the shader reads neither, but something has to be bound.
bool beginResolve(PhGpuCommandBuffer &commandBuffer, Kind kind,
                  const Samples &samples, const PhYuvEncoding &encoding,
                  const PhColorSpace &space, PhGpuTexture &destination,
                  const PhLightCurveTexture *light, PhGpuTexture &picture,
                  PhGpuSampler &sampler) {
  PhGpuPipeline *pipeline = ensurePipeline(kind, destination.format());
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

  const YuvBlock block =
      makeBlock(encoding, space, samples, destination, light);
  commandBuffer.bindGraphicsPipeline(*pipeline);
  commandBuffer.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
  commandBuffer.bindFragmentSampler(planesOf(kind),
                                    light ? light->entries : picture,
                                    light ? light->sampler : sampler);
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
                            PhGpuTexture &destination,
                            const PhColorSpace &space,
                            const PhLightCurveTexture *light) {
  if (!commandBuffer.isValid() || !luma.isValid() || !chroma.isValid() ||
      !destination.isValid())
    return false;
  // P010 when the planes are 16-bit.
  const Samples samples = luma.format() == PhGpuTextureFormat::R16
                              ? Samples{10, 64.0 / 65535.0}
                              : Samples{8, 1.0 / 255.0};
  if (!beginResolve(commandBuffer, Kind::Nv12, samples, encoding, space,
                    destination, light, luma, lumaSampler))
    return false;
  commandBuffer.bindFragmentSampler(0, luma, lumaSampler);
  commandBuffer.bindFragmentSampler(1, chroma, chromaSampler);
  endResolve(commandBuffer);
  return true;
}

bool PhYuvResolver::resolveUyvy(PhGpuCommandBuffer &commandBuffer,
                                PhGpuTexture &pairs, PhGpuSampler &sampler,
                                const PhYuvEncoding &encoding,
                                PhGpuTexture &destination,
                                const PhColorSpace &space,
                                const PhLightCurveTexture *light) {
  if (!commandBuffer.isValid() || !pairs.isValid() || !destination.isValid() ||
      !beginResolve(commandBuffer, Kind::Uyvy, {8, 1.0 / 255.0}, encoding,
                    space, destination, light, pairs, sampler))
    return false;
  commandBuffer.bindFragmentSampler(0, pairs, sampler);
  endResolve(commandBuffer);
  return true;
}

bool PhYuvResolver::resolveV210(PhGpuCommandBuffer &commandBuffer,
                                PhGpuTexture &groups, PhGpuSampler &sampler,
                                const PhYuvEncoding &encoding,
                                PhGpuTexture &destination,
                                const PhColorSpace &space,
                                const PhLightCurveTexture *light) {
  if (!commandBuffer.isValid() || !groups.isValid() || !destination.isValid() ||
      !beginResolve(commandBuffer, Kind::V210, {10, 1.0 / 1023.0}, encoding,
                    space, destination, light, groups, sampler))
    return false;
  commandBuffer.bindFragmentSampler(0, groups, sampler);
  endResolve(commandBuffer);
  return true;
}

bool PhYuvResolver::resolveRgb(PhGpuCommandBuffer &commandBuffer,
                               PhGpuTexture &picture, PhGpuSampler &sampler,
                               PhGpuTexture &destination,
                               const PhLightCurveTexture &light) {
  if (!commandBuffer.isValid() || !picture.isValid() ||
      !destination.isValid() ||
      !beginResolve(commandBuffer, Kind::Rgb, {8, 1.0 / 255.0}, {}, {},
                    destination, &light, picture, sampler))
    return false;
  commandBuffer.bindFragmentSampler(0, picture, sampler);
  endResolve(commandBuffer);
  return true;
}
