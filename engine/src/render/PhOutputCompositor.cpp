#include "render/PhOutputCompositor.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhColorSpace.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>

namespace {

struct BlendVertex {
  float x, y; // unit quad position in [0,1]
};

struct CropUniform {
  float crop[4]; // xy = source offset, zw = source scale (normalized)
};

struct BlendUniform {
  float widths[4]; // L, R, T, B
  float gammas[4]; // L, R, T, B
  float signal[4]; // x = PhOutputSignal
  // x = 1 when the texture holds linear light, y = 1 when its colour is not
  // premultiplied, z = 1 when the target holds 8 bits a channel, w = -1 for
  // every other layer: which way it is dithered
  float source[4];
  // x = PhColorTransfer, y = PhColorPrimaries of the signal; z = 1 to leave
  // an HDR layer as light, unencoded (drawing into the accumulator).
  float output[4];
};
static_assert(sizeof(BlendUniform) == 80);

// What a layer is drawn as for an HDR signal: light added up in the
// accumulator, or encoded into the target -- the accumulator itself, and the
// key, which is coverage rather than light.
enum class HdrStage { Light, Encoded };

} // namespace

struct PhOutputCompositor::Impl {
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuBuffer> vb;
  std::unique_ptr<PhGpuBuffer> ib;
  std::unique_ptr<PhGpuSampler> sampler;
  // One pipeline per colour format: a swapchain is BGRA8 on some platforms and
  // an offscreen readback target is RGBA8, and the format is part of the
  // pipeline.
  std::vector<std::pair<PhGpuTextureFormat, std::unique_ptr<PhGpuPipeline>>>
      pipelines;
  // For an HDR signal: the layers' light, added up at the target's size
  // before it is encoded once. Encoded layers would add as signal, and PQ's
  // half is a hundredth of its whole. One per size, since one compositor
  // serves every target (PhOutputServer); two of one size share one, which
  // each command buffer clears before it draws.
  // Shared, so one dropped from the cache outlives the render using it.
  std::vector<std::shared_ptr<PhGpuTexture>> accumulators;
  // Targets present from the main thread and the output worker both, and
  // either may be the first to want a pipeline or an accumulator.
  std::mutex cacheMutex;

  bool ensureShared(PhGpuDevice *device);
  PhGpuPipeline *ensurePipeline(PhGpuDevice *device,
                                PhGpuTextureFormat targetFormat);
  std::shared_ptr<PhGpuTexture>
  ensureAccumulator(PhGpuDevice *device, uint32_t width, uint32_t height);
  // Draw `layers` into the render pass open on a target of tw x th.
  void drawLayers(PhGpuCommandBuffer &commandBuffer,
                  const std::vector<const PhOutputFeed *> &layers, int tw,
                  int th, const PhColorSpace &output, HdrStage stage,
                  bool isTargetOf8Bits);
};

std::shared_ptr<PhGpuTexture>
PhOutputCompositor::Impl::ensureAccumulator(PhGpuDevice *device, uint32_t width,
                                            uint32_t height) {
  std::lock_guard lock(cacheMutex);
  for (const auto &accumulator : accumulators)
    if (accumulator->width() == width && accumulator->height() == height)
      return accumulator;
  // A few sizes at most: outputs that have closed are not worth a texture
  // the size of a screen each. One released here may still be in a command
  // buffer in flight; SDL keeps it until that has run.
  constexpr size_t kMaxSizes = 4;
  if (accumulators.size() >= kMaxSizes)
    accumulators.erase(accumulators.begin());
  auto texture = device->newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA16F);
  texture->setSize(width, height);
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  if (!texture->create())
    return nullptr;
  accumulators.push_back(std::move(texture));
  return accumulators.back();
}

void PhOutputCompositor::Impl::drawLayers(
    PhGpuCommandBuffer &commandBuffer,
    const std::vector<const PhOutputFeed *> &layers, int tw, int th,
    const PhColorSpace &output, HdrStage stage, bool isTargetOf8Bits) {
  commandBuffer.bindVertexBuffer(0, *vb, 0);
  commandBuffer.bindIndexBuffer(*ib, 0, true);
  float way = -1.0f;
  for (const PhOutputFeed *layer : layers) {
    way = -way;
    const PhOutputFeed &l = *layer;
    if (!l.texture || !l.texture->isValid())
      continue;
    const auto placed = PhOutputCompositor::placement(
        l, static_cast<float>(l.texture->width()),
        static_cast<float>(l.texture->height()), static_cast<float>(tw),
        static_cast<float>(th));
    if (!placed)
      continue;
    // Normalized crop (offset, scale); <= 0 width/height means whole source.
    float offX = l.srcX, offY = l.srcY, scaleX = l.srcW, scaleY = l.srcH;
    if (scaleX <= 0.0f) {
      offX = 0.0f;
      scaleX = 1.0f;
    }
    if (scaleY <= 0.0f) {
      offY = 0.0f;
      scaleY = 1.0f;
    }

    PhGpuViewport vp;
    vp.x = placed->x;
    vp.y = placed->y;
    vp.w = placed->w;
    vp.h = placed->h;
    commandBuffer.setViewport(vp);
    commandBuffer.setScissor(
        PhGpuScissor{static_cast<int32_t>(vp.x), static_cast<int32_t>(vp.y),
                     static_cast<int32_t>(vp.w), static_cast<int32_t>(vp.h)});

    CropUniform cu{{offX, offY, scaleX, scaleY}};
    commandBuffer.pushVertexUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&cu), sizeof(cu)));

    BlendUniform bu{
        {l.blend.widthL, l.blend.widthR, l.blend.widthT, l.blend.widthB},
        {l.blend.gammaL, l.blend.gammaR, l.blend.gammaT, l.blend.gammaB},
        {static_cast<float>(l.signal), 0.0f, 0.0f, 0.0f},
        {phHoldsLinearLight(l.texture->format()) ? 1.0f : 0.0f,
         l.premultiplied ? 0.0f : 1.0f, isTargetOf8Bits ? 1.0f : 0.0f, way},
        {static_cast<float>(output.transfer),
         static_cast<float>(output.primaries),
         stage == HdrStage::Light ? 1.0f : 0.0f, 0.0f}};
    commandBuffer.pushFragmentUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&bu), sizeof(bu)));

    commandBuffer.bindFragmentSampler(0, *l.texture, *sampler);
    commandBuffer.drawIndexed(6, 1, 0, 0, 0);
  }
}

bool PhOutputCompositor::Impl::ensureShared(PhGpuDevice *device) {
  if (shader)
    return true;

  auto sh = device->newShader();
  if (!sh->loadVertexBytecodeFromFile("exe://shader/edge_blend.vert.spv") ||
      !sh->loadFragmentBytecodeFromFile("exe://shader/edge_blend.frag.spv"))
    return false;
  sh->setVertexUniformBufferCount(1);
  sh->setFragmentSamplerCount(1);
  sh->setFragmentUniformBufferCount(1);
  if (!sh->create() || !sh->isValid())
    return false;

  BlendVertex verts[4] = {
      {0.0f, 0.0f}, // top-left
      {1.0f, 0.0f}, // top-right
      {1.0f, 1.0f}, // bottom-right
      {0.0f, 1.0f}, // bottom-left
  };
  auto vertBuf = device->newBuffer();
  vertBuf->setType(PhGpuBufferType::Vertex);
  vertBuf->setUsage(PhGpuBufferUsage::Static);
  vertBuf->setSize(sizeof(verts));
  if (!vertBuf->create())
    return false;
  vertBuf->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(verts), sizeof(verts)));

  uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
  auto idxBuf = device->newBuffer();
  idxBuf->setType(PhGpuBufferType::Index);
  idxBuf->setUsage(PhGpuBufferUsage::Static);
  idxBuf->setSize(sizeof(indices));
  if (!idxBuf->create())
    return false;
  idxBuf->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices), sizeof(indices)));

  auto smp = device->newSampler();
  smp->setMinFilter(PhGpuSamplerFilter::Linear);
  smp->setMagFilter(PhGpuSamplerFilter::Linear);
  smp->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  smp->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  smp->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!smp->create())
    return false;

  shader = std::move(sh);
  vb = std::move(vertBuf);
  ib = std::move(idxBuf);
  sampler = std::move(smp);
  return true;
}

PhGpuPipeline *
PhOutputCompositor::Impl::ensurePipeline(PhGpuDevice *device,
                                         PhGpuTextureFormat targetFormat) {
  std::lock_guard lock(cacheMutex);
  for (const auto &entry : pipelines)
    if (entry.first == targetFormat)
      return entry.second.get();

  if (!ensureShared(device))
    return nullptr;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;

  PhGpuVertexAttribute posAttr;
  posAttr.location = 0;
  posAttr.binding = 0;
  posAttr.format = PhGpuVertexFormat::Float2;
  posAttr.offset = 0;
  desc.vertexAttributes.push_back(posAttr);

  PhGpuVertexBinding vbind;
  vbind.binding = 0;
  vbind.stride = sizeof(BlendVertex);
  vbind.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vbind);

  desc.colorAttachmentFormats.push_back(targetFormat);
  desc.sampleCount =
      PhGpuSampleCount::Count1; // composited targets are single-sample
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = PhGpuTextureFormat::Unknown;
  // Additive over the clear: where edge-blended layers overlap their ramps sum
  // like overlapping projector light (no dark overwrite seam). Non-overlapping
  // cells are unaffected (layer + black = layer).
  desc.blendEnable = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::One;
  desc.dstColorBlendFactor = PhGpuBlendFactor::One;
  desc.colorBlendOp = PhGpuBlendOp::Add;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.alphaBlendOp = PhGpuBlendOp::Add;

  auto pipe = device->newPipeline();
  pipe->setDescriptor(desc);
  if (!pipe->create())
    return nullptr;

  pipelines.emplace_back(targetFormat, std::move(pipe));
  return pipelines.back().second.get();
}

PhOutputCompositor::PhOutputCompositor() : _impl(std::make_unique<Impl>()) {}

PhOutputCompositor::~PhOutputCompositor() { invalidate(); }

void PhOutputCompositor::invalidate() {
  if (!_impl)
    return;
  _impl->pipelines.clear();
  _impl->shader.reset();
  _impl->vb.reset();
  _impl->ib.reset();
  _impl->sampler.reset();
  _impl->accumulators.clear();
}

std::optional<PhOutputPlacement>
PhOutputCompositor::placement(const PhOutputFeed &l, float sourceWidth,
                              float sourceHeight, float targetWidth,
                              float targetHeight) {
  // Normalized crop; <= 0 width/height means the whole source.
  const float scaleX = l.srcW > 0.0f ? l.srcW : 1.0f;
  const float scaleY = l.srcH > 0.0f ? l.srcH : 1.0f;
  const int cw = static_cast<int>(scaleX * sourceWidth);
  const int ch = static_cast<int>(scaleY * sourceHeight);

  // Normalized placement -> destination pixel cell in the target.
  const int tw = static_cast<int>(targetWidth);
  const int th = static_cast<int>(targetHeight);
  const int cellX = static_cast<int>(l.dstX * targetWidth);
  const int cellY = static_cast<int>(l.dstY * targetHeight);
  int cellW = static_cast<int>(l.dstW * targetWidth);
  int cellH = static_cast<int>(l.dstH * targetHeight);
  if (cellW <= 0)
    cellW = tw - cellX;
  if (cellH <= 0)
    cellH = th - cellY;
  if (cw <= 0 || ch <= 0 || cellW <= 0 || cellH <= 0)
    return std::nullopt;

  // Aspect-fit the cropped source into the cell, letterboxed.
  const float srcAspect = static_cast<float>(cw) / static_cast<float>(ch);
  const float cellAspect =
      static_cast<float>(cellW) / static_cast<float>(cellH);
  int w = cellW, h = cellH;
  if (srcAspect > cellAspect)
    h = static_cast<int>(static_cast<float>(cellW) / srcAspect);
  else
    w = static_cast<int>(static_cast<float>(cellH) * srcAspect);
  PhOutputPlacement placed;
  placed.x = static_cast<float>(cellX + (cellW - w) / 2);
  placed.y = static_cast<float>(cellY + (cellH - h) / 2);
  placed.w = static_cast<float>(w);
  placed.h = static_cast<float>(h);
  return placed;
}

bool PhOutputCompositor::render(PhGpuCommandBuffer &commandBuffer,
                                PhGpuTexture &target,
                                const std::vector<PhOutputFeed> &layers,
                                const PhColor &clearColor,
                                const PhColorSpace &output) {
  if (!target.isValid())
    return false;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  PhGpuDevice *device = gs->device();

  PhGpuPipeline *pipeline = _impl->ensurePipeline(device, target.format());
  if (!pipeline)
    return false;

  const int tw = static_cast<int>(target.width());
  const int th = static_cast<int>(target.height());
  if (tw <= 0 || th <= 0)
    return false;

  const bool isOf8Bits = target.format() == PhGpuTextureFormat::RGBA8 ||
                         target.format() == PhGpuTextureFormat::BGRA8;
  std::vector<const PhOutputFeed *> drawn;
  drawn.reserve(layers.size() + 1);

  // SDR: one render pass -- clear the target once, then draw each layer into
  // its own aspect-fit viewport cell with crop + edge blend in the shader.
  if (output.transfer == PhColorTransfer::Sdr) {
    for (const auto &l : layers)
      drawn.push_back(&l);
    PhGpuColorTargetInfo color;
    color.texture = &target;
    color.clearColor = clearColor;
    color.clear = true;
    color.store = true;
    if (!commandBuffer.beginRenderPass(&color, 1))
      return false;
    commandBuffer.bindGraphicsPipeline(*pipeline);
    _impl->drawLayers(commandBuffer, drawn, tw, th, output, HdrStage::Encoded,
                      isOf8Bits);
    commandBuffer.endRenderPass();
    return true;
  }

  // HDR or light: the layers' light is added up first, over the clear colour's,
  // and encoded once -- so overlapping edge blends sum as the light of two
  // projectors does. A key is coverage, not light, and is drawn after.
  const std::shared_ptr<PhGpuTexture> accumulator = _impl->ensureAccumulator(
      device, static_cast<uint32_t>(tw), static_cast<uint32_t>(th));
  PhGpuPipeline *lightPipeline =
      accumulator ? _impl->ensurePipeline(device, accumulator->format())
                  : nullptr;
  if (!lightPipeline)
    return false;

  std::vector<const PhOutputFeed *> keys;
  for (const auto &l : layers)
    (l.signal == PhOutputSignal::Key ? keys : drawn).push_back(&l);

  const PhRgbF clearLight =
      phSignalToLinear({clearColor.r, clearColor.g, clearColor.b}, {});
  PhGpuColorTargetInfo light;
  light.texture = accumulator.get();
  light.clearColor =
      PhColor(clearLight.r, clearLight.g, clearLight.b, clearColor.a);
  light.clear = true;
  light.store = true;
  if (!commandBuffer.beginRenderPass(&light, 1))
    return false;
  commandBuffer.bindGraphicsPipeline(*lightPipeline);
  _impl->drawLayers(commandBuffer, drawn, tw, th, output, HdrStage::Light,
                    false);
  commandBuffer.endRenderPass();

  PhOutputFeed whole;
  whole.texture = accumulator.get();
  drawn.assign(1, &whole);
  drawn.insert(drawn.end(), keys.begin(), keys.end());
  PhGpuColorTargetInfo color;
  color.texture = &target;
  color.clearColor = PhColor(0.0f, 0.0f, 0.0f, 0.0f);
  color.clear = true;
  color.store = true;
  if (!commandBuffer.beginRenderPass(&color, 1))
    return false;
  commandBuffer.bindGraphicsPipeline(*pipeline);
  _impl->drawLayers(commandBuffer, drawn, tw, th, output, HdrStage::Encoded,
                    isOf8Bits);
  commandBuffer.endRenderPass();
  return true;
}