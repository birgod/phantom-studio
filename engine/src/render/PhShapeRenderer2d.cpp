#include "render/PhShapeRenderer2d.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhShape2d.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace {
struct VertUniform {
  float mvp[16];
};

// Every drawer builds the same few pipelines, so they are shared by the
// process: a scene of a thousand sprites holds one per shader, not a thousand.
// A GPU object holds its device weakly, so these may outlive it.
struct PipelineCache {
  struct Pipeline {
    std::unique_ptr<PhGpuShader> shader;
    std::shared_ptr<PhGpuPipeline> pipeline;
  };
  std::mutex mutex;
  std::unordered_map<std::string, Pipeline> pipelines;
  // The server the cache empties itself for when its device goes: a later
  // device (the engine initialized again) registers again.
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}
} // namespace

struct PhShapeRenderer2d::Impl {
  // Geometry of the last shape drawn, re-uploaded when it or its UV rewrite
  // changes.
  std::unique_ptr<PhGpuBuffer> vertexBuffer;
  std::unique_ptr<PhGpuBuffer> indexBuffer;
  uint32_t vertexCapacity = 0; // bytes
  uint32_t indexCapacity = 0;  // bytes
  const PhShape2d *uploadedShape = nullptr;
  uint64_t uploadedRevision = 0;
  bool uploadedFlipH = false;
  bool uploadedFlipV = false;
  PhRectf uploadedSource{0.0f, 0.0f, 1.0f, 1.0f};

  std::unique_ptr<PhGpuTexture> whiteTexture;
  std::unique_ptr<PhGpuSampler> whiteSampler;

  PhGpuPipeline *ensurePipeline(const PhMaterial2d &mat,
                                PhVertexLayout2d layout, PhBlendMode2d blend,
                                PhGpuTextureFormat colorFormat,
                                std::optional<PhGpuSampleCount> sampleCount);
  bool uploadShape(const PhShape2d &shape, bool flipH, bool flipV,
                   const PhRectf &source);
  bool ensureWhite();
};

PhGpuPipeline *PhShapeRenderer2d::Impl::ensurePipeline(
    const PhMaterial2d &mat, PhVertexLayout2d layout, PhBlendMode2d blend,
    PhGpuTextureFormat colorFormat,
    std::optional<PhGpuSampleCount> requestedSamples) {
  const char *layoutTag = layout == PhVertexLayout2d::PosUV      ? "/uv"
                          : layout == PhVertexLayout2d::PosAlpha ? "/alpha"
                                                                 : "/pos";
  const char *blendTag = blend == PhBlendMode2d::Additive   ? "/add"
                         : blend == PhBlendMode2d::Multiply ? "/mul"
                                                            : "/over";
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  const PhGpuSampleCount sampleCount =
      requestedSamples.value_or(gs->msaaSampleCount());
  std::string key = std::string(mat.shaderKey()) + layoutTag + blendTag + "/" +
                    std::to_string(static_cast<int>(colorFormat)) + "x" +
                    std::to_string(static_cast<int>(sampleCount));
  auto &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  if (auto it = cache.pipelines.find(key); it != cache.pipelines.end())
    return it->second.pipeline.get();
  // Emptied while the device can still destroy what it holds.
  if (cache.teardownServer != gs) {
    cache.teardownServer = gs;
    gs->addDeviceTeardownHandler([] {
      auto &cache = pipelineCache();
      std::lock_guard lock(cache.mutex);
      cache.pipelines.clear();
      cache.teardownServer = nullptr;
    });
  }

  auto *device = gs->device();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile(mat.vertShaderPath()) ||
      !shader->loadFragmentBytecodeFromFile(mat.fragShaderPath()))
    return nullptr;
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount((mat.usesTexture() ? 1 : 0) +
                                  (mat.lookupTexture() ? 1 : 0));
  // The material's block, then the colour block (color2d.hlsli).
  shader->setFragmentUniformBufferCount(2);
  if (!shader->create() || !shader->isValid())
    return nullptr;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;

  PhGpuVertexAttribute pos;
  pos.location = 0;
  pos.binding = 0;
  pos.format = PhGpuVertexFormat::Float2;
  pos.offset = 0;
  desc.vertexAttributes.push_back(pos);

  if (layout != PhVertexLayout2d::Pos) {
    PhGpuVertexAttribute second;
    second.location = 1;
    second.binding = 0;
    second.format = layout == PhVertexLayout2d::PosUV
                        ? PhGpuVertexFormat::Float2
                        : PhGpuVertexFormat::Float;
    second.offset = sizeof(float) * 2;
    desc.vertexAttributes.push_back(second);
  }

  PhGpuVertexBinding vb;
  vb.binding = 0;
  vb.stride = layout == PhVertexLayout2d::PosUV      ? 16u
              : layout == PhVertexLayout2d::PosAlpha ? 12u
                                                     : 8u;
  vb.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vb);

  desc.colorAttachmentFormats.push_back(colorFormat);
  desc.sampleCount = sampleCount;
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = PhGpuTextureFormat::Unknown;
  desc.blendEnable = true;
  desc.colorBlendOp = PhGpuBlendOp::Add;
  desc.alphaBlendOp = PhGpuBlendOp::Add;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  if (blend == PhBlendMode2d::Additive) {
    // Opaque content sums exactly (SrcAlpha == One), so overlapping layers add
    // up the way projected light does; alpha below 1 still fades the addition.
    desc.dstColorBlendFactor = PhGpuBlendFactor::One;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
  } else if (blend == PhBlendMode2d::Multiply) {
    // dst * src, with nothing of src added. What is underneath is what gets
    // shaped -- an edge-blend ramp dims the finished image rather than drawing
    // anything of its own. Alpha is left alone: the surface keeps its coverage.
    // The source's alpha takes no part here, so the shader fades the factor by
    // it (phBlendOutput in color2d.hlsli).
    desc.srcColorBlendFactor = PhGpuBlendFactor::Zero;
    desc.dstColorBlendFactor = PhGpuBlendFactor::SrcColor;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::Zero;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
  } else {
    desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  }

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return nullptr;

  PipelineCache::Pipeline entry;
  entry.shader = std::move(shader);
  entry.pipeline = std::move(pipeline);
  auto *raw = entry.pipeline.get();
  cache.pipelines.emplace(std::move(key), std::move(entry));
  return raw;
}

bool PhShapeRenderer2d::Impl::uploadShape(const PhShape2d &shape, bool flipH,
                                          bool flipV, const PhRectf &source) {
  if (uploadedShape == &shape && uploadedRevision == shape.revision &&
      uploadedFlipH == flipH && uploadedFlipV == flipV &&
      uploadedSource == source && vertexBuffer && indexBuffer)
    return true;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  const uint32_t vbytes =
      static_cast<uint32_t>(shape.vertices.size() * sizeof(float));
  const uint32_t ibytes =
      static_cast<uint32_t>(shape.indices.size() * sizeof(uint32_t));
  if (vbytes == 0 || ibytes == 0)
    return false;

  // Copy so flip and crop can rewrite the UVs without touching the provider's
  // shape.
  std::vector<float> verts = shape.vertices;
  const bool cropped = source != PhRectf(0.0f, 0.0f, 1.0f, 1.0f);
  if (shape.layout == PhVertexLayout2d::PosUV && (flipH || flipV || cropped)) {
    for (size_t i = 0; i + 3 < verts.size(); i += 4) {
      if (flipH)
        verts[i + 2] = 1.0f - verts[i + 2];
      if (flipV)
        verts[i + 3] = 1.0f - verts[i + 3];
      verts[i + 2] = source.x() + verts[i + 2] * source.width();
      verts[i + 3] = source.y() + verts[i + 3] * source.height();
    }
  }

  if (!vertexBuffer || vertexCapacity < vbytes) {
    vertexBuffer = device->newBuffer();
    vertexBuffer->setType(PhGpuBufferType::Vertex);
    vertexBuffer->setUsage(PhGpuBufferUsage::Static);
    vertexBuffer->setSize(vbytes);
    if (!vertexBuffer->create())
      return false;
    vertexCapacity = vbytes;
  }
  if (!indexBuffer || indexCapacity < ibytes) {
    indexBuffer = device->newBuffer();
    indexBuffer->setType(PhGpuBufferType::Index);
    indexBuffer->setUsage(PhGpuBufferUsage::Static);
    indexBuffer->setSize(ibytes);
    if (!indexBuffer->create())
      return false;
    indexCapacity = ibytes;
  }

  vertexBuffer->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(verts.data()), vbytes));
  indexBuffer->update(PhByteArray(
      reinterpret_cast<const uint8_t *>(shape.indices.data()), ibytes));
  uploadedShape = &shape;
  uploadedRevision = shape.revision;
  uploadedFlipH = flipH;
  uploadedFlipV = flipV;
  uploadedSource = source;
  return true;
}

bool PhShapeRenderer2d::Impl::ensureWhite() {
  if (whiteTexture && whiteTexture->isValid())
    return true;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  auto tex = device->newTexture();
  tex->setType(PhGpuTextureType::Texture2D);
  tex->setFormat(PhGpuTextureFormat::RGBA8);
  tex->setUsage(PhGpuTextureUsage::Sampler);
  tex->setSize(1, 1);
  tex->setMipLevels(1);
  if (!tex->create())
    return false;
  PhImage white(1, 1, PhImage::Format::RGBA8);
  white.fill(255, 255, 255, 255);
  auto cmd = device->acquireCommandBuffer();
  if (!cmd)
    return false;
  tex->uploadFromImage(*cmd, white);
  cmd->submit();

  auto sampler = device->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Nearest);
  sampler->setMagFilter(PhGpuSamplerFilter::Nearest);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return false;

  whiteTexture = std::move(tex);
  whiteSampler = std::move(sampler);
  return true;
}

PhShapeRenderer2d::PhShapeRenderer2d() : _impl(std::make_unique<Impl>()) {}
PhShapeRenderer2d::~PhShapeRenderer2d() = default;

bool PhShapeRenderer2d::draw(PhGpuCommandBuffer &cb, const PhShapeDraw2d &d) {
  if (!d.shape || d.shape->empty() || !d.material)
    return false;
  const PhMaterial2d &material = *d.material;

  const bool hasTexture =
      d.texture && d.texture->isValid() && d.sampler && d.sampler->isValid();
  const PhBlendMode2d blend = material.requiredBlendMode().value_or(d.blend);
  auto *pipeline = _impl->ensurePipeline(material, d.shape->layout, blend,
                                         d.colorFormat, d.sampleCount);
  if (!pipeline)
    return false;
  // Asked for before anything is bound: a pipeline that declares the sampler
  // cannot be drawn with it missing, so a table that is not there is a draw
  // that does not happen.
  PhTextureResource *lookup = material.lookupTexture();
  PhGpuTexture *lookupTexture = lookup ? lookup->gpuTexture() : nullptr;
  PhGpuSampler *lookupSampler = lookup ? lookup->gpuSampler() : nullptr;
  if (lookup && (!lookupTexture || !lookupTexture->isValid() ||
                 !lookupSampler || !lookupSampler->isValid()))
    return false;
  if (!_impl->uploadShape(*d.shape, d.flipHorizontal, d.flipVertical, d.source))
    return false;

  cb.bindGraphicsPipeline(*pipeline);
  cb.bindVertexBuffer(0, *_impl->vertexBuffer, 0);
  cb.bindIndexBuffer(*_impl->indexBuffer, 0, false); // 32-bit indices

  VertUniform vert{};
  std::memcpy(vert.mvp, d.mvp.data(), sizeof(float) * 16);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&vert), sizeof(vert)));

  // What the bound texture holds: the white texel stands in as a signal.
  bool sourceLinear = false;
  if (material.usesTexture()) {
    PhGpuTexture *g = d.texture;
    PhGpuSampler *s = d.sampler;
    if (!hasTexture && _impl->ensureWhite()) {
      g = _impl->whiteTexture.get();
      s = _impl->whiteSampler.get();
    }
    if (g && s) {
      cb.bindFragmentSampler(0, *g, *s);
      sourceLinear = phHoldsLinearLight(g->format());
    }
  }
  if (lookup)
    cb.bindFragmentSampler(1, *lookupTexture, *lookupSampler);

  cb.pushFragmentUniformData(
      0, material.fragmentUniform(d.opacity, hasTexture, d.tint));
  const PhColorBlock2d colorBlock =
      phColorBlock2d(sourceLinear, phHoldsLinearLight(d.colorFormat),
                     blend == PhBlendMode2d::Multiply);
  cb.pushFragmentUniformData(
      1, PhByteArray(reinterpret_cast<const uint8_t *>(&colorBlock),
                     sizeof(colorBlock)));

  cb.drawIndexed(d.shape->indexCount(), 1, 0, 0, 0);
  return true;
}

void PhShapeRenderer2d::release() {
  _impl->vertexBuffer.reset();
  _impl->indexBuffer.reset();
  _impl->vertexCapacity = 0;
  _impl->indexCapacity = 0;
  _impl->uploadedShape = nullptr;
  _impl->whiteTexture.reset();
  _impl->whiteSampler.reset();
}
