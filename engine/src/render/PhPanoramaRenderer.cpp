#include "render/PhPanoramaRenderer.hpp"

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
#include "math/PhCubeFace.hpp"
#include "render/PhPostProcessChain.hpp"

#include <cmath>
#include <cstring>

namespace {

// 3x3 holds the six with room to spare, and a square grid keeps the index
// arithmetic to a divide.
constexpr uint32_t TilesPerSide = 3;

// Fragment uniform block -- must match panorama.frag.hlsl PanoramaBlock.
struct PanoramaBlock {
  float params[4]; // x=layout, y=tiles per side, z=one atlas texel
  float clearColor[4];
};
static_assert(sizeof(PanoramaBlock) == 32, "PanoramaBlock must be 32 bytes");

} // namespace

struct PhPanoramaRenderer::Impl {
  std::unique_ptr<PhGpuTexture> faces;
  std::unique_ptr<PhGpuTexture> depth;
  std::unique_ptr<PhGpuSampler> sampler;
  std::unique_ptr<PhGpuShader> shader;
  std::shared_ptr<PhGpuPipeline> pipeline;
  int faceSize = 0;

  bool ensurePipeline();
};

bool PhPanoramaRenderer::Impl::ensurePipeline() {
  if (pipeline && pipeline->isValid())
    return true;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  auto gpuShader = device->newShader();
  if (!gpuShader->loadVertexBytecodeFromFile(
          "exe://shader/fullscreen.vert.spv") ||
      !gpuShader->loadFragmentBytecodeFromFile(
          "exe://shader/panorama.frag.spv")) {
    PH_LOG_ERROR("PhPanoramaRenderer: failed to load shaders");
    return false;
  }
  gpuShader->setVertexUniformBufferCount(0);
  gpuShader->setFragmentSamplerCount(1);
  gpuShader->setFragmentUniformBufferCount(1);
  if (!gpuShader->create() || !gpuShader->isValid())
    return false;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = gpuShader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {PhPostProcessChain::HdrFormat};
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;

  auto created = device->newPipeline();
  created->setDescriptor(desc);
  if (!created->create()) {
    PH_LOG_ERROR("PhPanoramaRenderer: pipeline create failed");
    return false;
  }

  shader = std::move(gpuShader);
  pipeline = std::move(created);
  return true;
}

PhPanoramaRenderer::PhPanoramaRenderer() : _impl(std::make_unique<Impl>()) {}
PhPanoramaRenderer::~PhPanoramaRenderer() = default;

bool PhPanoramaRenderer::ensureCreated(int faceSize,
                                       const PhColor &clearColor) {
  if (faceSize <= 0)
    return false;
  if (isValid() && _impl->faceSize == faceSize &&
      _impl->faces->clearColor() == clearColor)
    return true;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  const auto atlas = static_cast<uint32_t>(faceSize) * TilesPerSide;

  auto faces = device->newTexture();
  faces->setType(PhGpuTextureType::Texture2D);
  // The faces hold scene light, not display colour: they are graded once, after
  // they have been folded into the panorama.
  faces->setFormat(PhPostProcessChain::HdrFormat);
  faces->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  faces->setSize(atlas, atlas);
  faces->setMipLevels(1);
  faces->setClearColor(clearColor);
  if (!faces->create()) {
    PH_LOG_ERROR("PhPanoramaRenderer: face target create failed");
    return false;
  }

  auto depth = device->newTexture();
  depth->setType(PhGpuTextureType::Texture2D);
  depth->setFormat(PhGpuTextureFormat::D32F);
  depth->setUsage(PhGpuTextureUsage::DepthStencilTarget |
                  PhGpuTextureUsage::Sampler);
  depth->setSize(atlas, atlas);
  depth->setMipLevels(1);
  if (!depth->create()) {
    PH_LOG_ERROR("PhPanoramaRenderer: depth target create failed");
    return false;
  }

  auto sampler = device->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Linear);
  sampler->setMagFilter(PhGpuSamplerFilter::Linear);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return false;

  _impl->faces = std::move(faces);
  _impl->depth = std::move(depth);
  _impl->sampler = std::move(sampler);
  _impl->faceSize = faceSize;
  return true;
}

void PhPanoramaRenderer::faceViewport(uint32_t face, int &x, int &y,
                                      int &size) const {
  const uint32_t index = face % PhCubeFace::Count;
  x = static_cast<int>(index % TilesPerSide) * _impl->faceSize;
  y = static_cast<int>(index / TilesPerSide) * _impl->faceSize;
  size = _impl->faceSize;
}

PhGpuTexture *PhPanoramaRenderer::faceTexture() const {
  return _impl->faces.get();
}
PhGpuTexture *PhPanoramaRenderer::faceDepth() const {
  return _impl->depth.get();
}
uint32_t PhPanoramaRenderer::tilesPerSide() const { return TilesPerSide; }
int PhPanoramaRenderer::faceSize() const { return _impl->faceSize; }

bool PhPanoramaRenderer::isValid() const {
  return _impl->faces && _impl->faces->isValid() && _impl->depth &&
         _impl->depth->isValid() && _impl->sampler && _impl->sampler->isValid();
}

bool PhPanoramaRenderer::composite(PhGpuCommandBuffer &commandBuffer,
                                   PhGpuTexture &target,
                                   PhEnvironmentLayout layout,
                                   const PhColor &background) {
  if (!isValid() || !_impl->ensurePipeline())
    return false;

  PhGpuColorTargetInfo colorInfo;
  colorInfo.texture = &target;
  // The draw covers every texel, so the clear only has to be the cheap one.
  colorInfo.clearColor = target.clearColor();
  colorInfo.clear = true;
  colorInfo.store = true;
  if (!commandBuffer.beginRenderPass(&colorInfo, 1, nullptr))
    return false;

  commandBuffer.bindGraphicsPipeline(*_impl->pipeline);
  commandBuffer.bindFragmentSampler(0, *_impl->faces, *_impl->sampler);

  PanoramaBlock block{};
  block.params[0] = static_cast<float>(static_cast<int32_t>(layout));
  block.params[1] = static_cast<float>(TilesPerSide);
  block.params[2] =
      _impl->faceSize > 0 ? 1.0f / static_cast<float>(_impl->faceSize) : 0.0f;
  // Display-space colour into a linear target, as everywhere else that a
  // background is authored rather than lit -- and premultiplied, as the scene
  // targets are.
  block.clearColor[0] = std::pow(background.r, 2.2f) * background.a;
  block.clearColor[1] = std::pow(background.g, 2.2f) * background.a;
  block.clearColor[2] = std::pow(background.b, 2.2f) * background.a;
  block.clearColor[3] = background.a;

  commandBuffer.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
  commandBuffer.draw(3);
  commandBuffer.endRenderPass();
  return true;
}

void PhPanoramaRenderer::invalidate() {
  _impl->faces.reset();
  _impl->depth.reset();
  _impl->sampler.reset();
  _impl->pipeline.reset();
  _impl->shader.reset();
  _impl->faceSize = 0;
}
