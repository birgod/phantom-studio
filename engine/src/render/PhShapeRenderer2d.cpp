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
#include "gpu/PhGpuUploads.hpp"
#include "render/PhGeometryPool.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhTargetTerms.hpp"
#include "render/PhVectorRenderer2d.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <atomic>
#include <compare>
#include <cstring>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
struct VertUniform {
  float mvp[16];
};

// What a draw does with the stencil there is.
enum class Stencil : uint8_t {
  Ignored,
  Once,    // draws where there is nothing yet, and notes that
  Cleared, // draws nothing, and has nothing there again
};

struct PipelineKey {
  PhVertexLayout2d layout;
  PhBlendMode2d blend;
  PhGpuTextureFormat format;
  PhGpuSampleCount samples;
  PhGpuTextureFormat depthStencil; // of the pass
  Stencil stencil = Stencil::Ignored;
  auto operator<=>(const PipelineKey &) const = default;
};

// A shader and the pipelines made of it, which differ in what they draw and
// into what. Let go of whole (dropShader): whatever is being built of it on
// another thread ends up in here, and goes with it.
struct ShaderPipelines {
  std::shared_ptr<PhGpuShader> shader;
  std::map<PipelineKey, std::shared_ptr<PhGpuPipeline>> pipelines;
};

// Every drawer builds the same few pipelines, so they are shared by the
// process: a scene of a thousand sprites holds one per shader, not a thousand.
// A GPU object holds its device weakly, so these may outlive it.
struct PipelineCache {
  std::mutex mutex; // what the entries hold, too
  std::unordered_map<std::string, std::shared_ptr<ShaderPipelines>> shaders;
  // The server the cache empties itself for when its device goes: a later
  // device (the engine initialized again) registers again.
  PhGpuServer *teardownServer = nullptr;
  // Another one whenever something was let go of.
  std::atomic<uint64_t> generation{1};
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

std::shared_ptr<PhGpuShader> buildShader(PhGpuDevice &device,
                                         const PhMaterial2d &material) {
  std::shared_ptr<PhGpuShader> shader = device.newShader();
  if (!shader->loadVertexBytecodeFromFile(material.vertShaderPath()) ||
      !shader->loadFragmentBytecodeFromFile(material.fragShaderPath()))
    return nullptr;
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(
      (material.usesTexture() ? 1 : 0) +
      static_cast<uint32_t>(material.extraTextures().size()));
  // The material's block, then the colour block (color2d.hlsli).
  shader->setFragmentUniformBufferCount(2);
  if (!shader->create() || !shader->isValid())
    return nullptr;
  return shader;
}

std::shared_ptr<PhGpuPipeline> buildPipeline(PhGpuDevice &device,
                                             PhGpuShader &shader,
                                             const PipelineKey &key) {
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = &shader;
  desc.topology = PhGpuPrimitiveTopology::TriangleList;

  const auto add = [&](PhGpuVertexFormat format, uint32_t floatsBefore) {
    PhGpuVertexAttribute attribute;
    attribute.location = static_cast<uint32_t>(desc.vertexAttributes.size());
    attribute.binding = 0;
    attribute.format = format;
    attribute.offset = static_cast<uint32_t>(sizeof(float)) * floatsBefore;
    desc.vertexAttributes.push_back(attribute);
  };
  add(PhGpuVertexFormat::Float2, 0);
  switch (key.layout) {
  case PhVertexLayout2d::Pos:
    break;
  case PhVertexLayout2d::PosUV:
    add(PhGpuVertexFormat::Float2, 2);
    break;
  case PhVertexLayout2d::PosAlpha:
    add(PhGpuVertexFormat::Float, 2);
    break;
  case PhVertexLayout2d::PosPaint:
    add(PhGpuVertexFormat::Float4, 2);
    break;
  case PhVertexLayout2d::PosUVMix:
    add(PhGpuVertexFormat::Float2, 2);
    add(PhGpuVertexFormat::Float2, 4);
    add(PhGpuVertexFormat::Float4, 6);
    break;
  }

  PhGpuVertexBinding vb;
  vb.binding = 0;
  PhShape2d ofLayout;
  ofLayout.layout = key.layout;
  vb.stride = ofLayout.stride();
  vb.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vb);

  desc.colorAttachmentFormats.push_back(key.format);
  desc.sampleCount = key.samples;
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = key.depthStencil;
  desc.blendEnable = true;
  desc.colorBlendOp = PhGpuBlendOp::Add;
  desc.alphaBlendOp = PhGpuBlendOp::Add;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  if (key.blend == PhBlendMode2d::Additive) {
    // Opaque content sums exactly (SrcAlpha == One), so overlapping layers add
    // up the way projected light does; alpha below 1 still fades the addition.
    desc.dstColorBlendFactor = PhGpuBlendFactor::One;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    // An 8-bit alpha ends at 1. A float one would go past it, and take away
    // what the picture is then drawn over.
    desc.dstAlphaBlendFactor = phHoldsLinearLight(key.format)
                                   ? PhGpuBlendFactor::OneMinusSrcAlpha
                                   : PhGpuBlendFactor::One;
  } else if (key.blend == PhBlendMode2d::Multiply) {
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

  if (key.stencil != Stencil::Ignored) {
    // With a reference of 0.
    using Op = PhGpuStencilOp;
    const bool isOnce = key.stencil == Stencil::Once;
    desc.stencilTestEnable = true;
    desc.stencilFront = {
        isOnce ? PhGpuCompareOp::Equal : PhGpuCompareOp::Always, Op::Keep,
        Op::Keep, isOnce ? Op::IncrementAndClamp : Op::Zero};
    desc.stencilBack = desc.stencilFront;
    desc.stencilCompareMask = 0xff;
    desc.stencilWriteMask = 0xff;
    if (!isOnce) {
      desc.colorWriteMask = PhGpuColorComponent::None;
      desc.blendEnable = false;
    }
  }

  std::shared_ptr<PhGpuPipeline> pipeline = device.newPipeline();
  pipeline->setDescriptor(desc);
  return pipeline->create() ? pipeline : nullptr;
}

// The pipeline for a draw, made if there is none yet. ⚠️ Held by whoever draws
// with it until the draw is made: the cache may let go of it on another thread
// (dropShader). Built outside the cache's lock, so that preparing one does not
// stop the draws that have theirs; two threads after the same one may both
// build it, and the first is kept.
std::shared_ptr<PhGpuPipeline> pipelineFor(const PhMaterial2d &material,
                                           const PipelineKey &key) {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  auto &cache = pipelineCache();
  std::shared_ptr<ShaderPipelines> made;
  std::shared_ptr<PhGpuShader> shader;
  {
    std::lock_guard lock(cache.mutex);
    auto &entry = cache.shaders[material.shaderKey()];
    if (!entry)
      entry = std::make_shared<ShaderPipelines>();
    made = entry;
    if (auto it = made->pipelines.find(key); it != made->pipelines.end())
      return it->second;
    shader = made->shader;
    // Emptied while the device can still destroy what it holds.
    if (cache.teardownServer != gs) {
      cache.teardownServer = gs;
      gs->addDeviceTeardownHandler([] {
        auto &cache = pipelineCache();
        std::lock_guard lock(cache.mutex);
        cache.shaders.clear();
        ++cache.generation;
        cache.teardownServer = nullptr;
      });
    }
  }

  if (!shader)
    shader = buildShader(*gs->device(), material);
  if (!shader)
    return nullptr;
  auto pipeline = buildPipeline(*gs->device(), *shader, key);
  if (!pipeline)
    return nullptr;

  std::lock_guard lock(cache.mutex);
  if (!made->shader)
    made->shader = std::move(shader);
  return made->pipelines.try_emplace(key, std::move(pipeline)).first->second;
}

PhGpuSampleCount samplesOf(std::optional<PhGpuSampleCount> asked) {
  if (asked)
    return *asked;
  const auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  return gs ? gs->msaaSampleCount() : PhGpuSampleCount::Count1;
}
} // namespace

void PhColorBlock2d::showPart(const PhRectf &source,
                              const PhGpuTexture &texture) {
  if (source == PhRectf(0.0f, 0.0f, 1.0f, 1.0f)) {
    std::ranges::fill(part, 0.0f);
    return;
  }
  const auto side = [&](int axis, float from, float length, uint32_t texels) {
    const float half =
        std::min(0.5f / static_cast<float>(std::max(texels, 1u)), length / 2);
    part[axis] = from + half;
    part[axis + 2] = from + length - half;
  };
  side(0, source.x(), source.width(), texture.width());
  side(1, source.y(), source.height(), texture.height());
}

struct PhShapeRenderer2d::Impl {
  // Geometry of the last shape drawn, re-uploaded when it or its UV rewrite
  // changes.
  PhGeometryPool::Place vertices, indices;
  const PhShape2d *uploadedShape = nullptr;
  uint64_t uploadedRevision = 0;
  PhRectf uploadedBounds;
  bool uploadedFlipH = false;
  bool uploadedFlipV = false;
  PhRectf uploadedSource{0.0f, 0.0f, 1.0f, 1.0f};

  // Of the last draw: looked up by name, it would be a lock and a search for
  // every one. And what cleared the stencil after it.
  struct Known {
    std::weak_ptr<PhGpuPipeline> pipeline;
    std::string shader;
    PipelineKey key{};
    uint64_t generation = 0; // PipelineCache::generation
  };
  Known drawn, cleared;
  std::shared_ptr<PhGpuPipeline> pipelineOf(const PhMaterial2d &material,
                                            const PipelineKey &key);

  std::unique_ptr<PhGpuTexture> whiteTexture;
  std::unique_ptr<PhGpuSampler> whiteSampler;

  // With what else is sent, or by itself.
  bool uploadShape(const PhShapeDraw2d &draw, PhGpuUploads *with = nullptr);
  bool ensureWhite();
};

bool PhShapeRenderer2d::Impl::uploadShape(const PhShapeDraw2d &draw,
                                          PhGpuUploads *with) {
  const PhShape2d &shape = *draw.shape;
  const bool flipH = draw.flipHorizontal, flipV = draw.flipVertical;
  const PhRectf &source = draw.source;
  if (uploadedShape == &shape && uploadedRevision == shape.revision &&
      uploadedFlipH == flipH && uploadedFlipV == flipV &&
      uploadedSource == source && vertices.isValid() && indices.isValid())
    return true;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device() || shape.vertices.empty() || shape.indices.empty())
    return false;

  // Copied where flip and crop rewrite the UVs: the provider's shape is left
  // as it is.
  std::vector<float> rewritten;
  const bool cropped = source != PhRectf(0.0f, 0.0f, 1.0f, 1.0f);
  if (shape.layout == PhVertexLayout2d::PosUV && (flipH || flipV || cropped)) {
    rewritten = shape.vertices;
    for (size_t i = 0; i + 3 < rewritten.size(); i += 4) {
      if (flipH)
        rewritten[i + 2] = 1.0f - rewritten[i + 2];
      if (flipV)
        rewritten[i + 3] = 1.0f - rewritten[i + 3];
      rewritten[i + 2] = source.x() + rewritten[i + 2] * source.width();
      rewritten[i + 3] = source.y() + rewritten[i + 3] * source.height();
    }
  }
  const auto bytesOf = [](const auto &list) {
    return std::span(reinterpret_cast<const uint8_t *>(list.data()),
                     list.size() * sizeof(list[0]));
  };
  PhGpuDevice &device = *gs->device();
  const auto send = [&](PhGeometryPool::Place &to, PhGpuBufferType type,
                        std::span<const uint8_t> data) {
    if (!to.isValid() || to.size() < data.size())
      to = PhGeometryPool::take(device, type,
                                static_cast<uint32_t>(data.size()));
    return PhGeometryPool::send(device, to, data, with);
  };
  uploadedShape = nullptr;
  if (!send(vertices, PhGpuBufferType::Vertex,
            bytesOf(rewritten.empty() ? shape.vertices : rewritten)) ||
      !send(indices, PhGpuBufferType::Index, bytesOf(shape.indices)))
    return false;
  uploadedShape = &shape;
  uploadedRevision = shape.revision;
  uploadedBounds = shape.bounds();
  uploadedFlipH = flipH;
  uploadedFlipV = flipV;
  uploadedSource = source;
  return true;
}

std::shared_ptr<PhGpuPipeline>
PhShapeRenderer2d::Impl::pipelineOf(const PhMaterial2d &material,
                                    const PipelineKey &key) {
  const uint64_t generation = pipelineCache().generation;
  Known &last = key.stencil == Stencil::Cleared ? cleared : drawn;
  if (last.generation == generation && last.key == key &&
      last.shader == material.shaderKey())
    if (auto known = last.pipeline.lock())
      return known;
  auto found = pipelineFor(material, key);
  last = {found, material.shaderKey(), key, generation};
  return found;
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
  PipelineKey key{d.shape->layout, blend, d.colorFormat,
                  samplesOf(d.sampleCount), cb.depthStencilFormat()};
  const bool isOnce = d.once && key.depthStencil != PhGpuTextureFormat::Unknown;
  if (isOnce)
    key.stencil = Stencil::Once;
  const auto pipeline = _impl->pipelineOf(material, key);
  key.stencil = Stencil::Cleared;
  const auto clearing = isOnce ? _impl->pipelineOf(material, key) : nullptr;
  if (!pipeline || (isOnce && !clearing))
    return false;
  // All asked for before anything is bound: a pipeline that declares a sampler
  // cannot be drawn with it missing, so a table that is not there is a draw
  // that does not happen.
  struct Bound {
    PhGpuTexture *texture;
    PhGpuSampler *sampler;
  };
  std::vector<Bound> bound;
  const auto bind = [&](PhGpuTexture *texture, PhGpuSampler *sampler) {
    if (!texture || !texture->isValid() || !sampler || !sampler->isValid()) {
      if (!_impl->ensureWhite())
        return false;
      texture = _impl->whiteTexture.get();
      sampler = _impl->whiteSampler.get();
    }
    bound.push_back({texture, sampler});
    return true;
  };
  // What the bound texture holds: the white texel stands in as a signal.
  bool sourceLinear = false;
  if (material.usesTexture()) {
    if (!bind(d.texture, d.sampler))
      return false;
    sourceLinear = phHoldsLinearLight(bound.front().texture->format());
  }
  for (const auto &[texture, required, drawn, drawnSampler] :
       material.extraTextures()) {
    PhGpuTexture *gpu = texture ? texture->gpuTexture() : drawn;
    PhGpuSampler *sampler = texture ? texture->gpuSampler() : drawnSampler;
    if (required &&
        (!gpu || !gpu->isValid() || !sampler || !sampler->isValid()))
      return false;
    if (!bind(gpu, sampler))
      return false;
  }
  if (!_impl->uploadShape(d))
    return false;

  cb.bindGraphicsPipeline(*pipeline);
  if (isOnce)
    cb.setStencilReference(0);
  cb.bindVertexBuffer(0, _impl->vertices.buffer(), _impl->vertices.offset());
  cb.bindIndexBuffer(_impl->indices.buffer(), 0, false); // 32-bit indices

  VertUniform vert{};
  std::memcpy(vert.mvp, d.mvp.data(), sizeof(float) * 16);
  const auto bytesOf = [](const auto &block) {
    return std::span(reinterpret_cast<const uint8_t *>(&block), sizeof(block));
  };
  cb.pushVertexUniformData(0, bytesOf(vert));

  for (uint32_t slot = 0; slot < bound.size(); ++slot)
    cb.bindFragmentSampler(slot, *bound[slot].texture, *bound[slot].sampler);

  cb.pushFragmentUniformData(
      0, material.fragmentUniform(d.opacity, hasTexture, d.tint));
  PhColorBlock2d colorBlock = phColorBlock2d(
      sourceLinear, phHoldsLinearLight(d.colorFormat),
      blend == PhBlendMode2d::Multiply, hasTexture && d.premultiplied);
  colorBlock.colorSpaces[1] = phTargetTerms(d.colorFormat);
  if (hasTexture)
    colorBlock.showPart(d.source, *d.texture);
  cb.pushFragmentUniformData(1, bytesOf(colorBlock));

  const auto drawAll = [&] {
    cb.drawIndexed(d.shape->indexCount(), 1,
                   _impl->indices.offset() / sizeof(uint32_t), 0, 0);
  };
  drawAll();
  if (isOnce) {
    cb.bindGraphicsPipeline(*clearing);
    cb.setStencilReference(0);
    drawAll();
  }
  return true;
}

void PhShapeRenderer2d::upload(PhGpuUploads &uploads,
                               const PhShapeDraw2d &draw) {
  if (draw.shape && !draw.shape->empty())
    _impl->uploadShape(draw, &uploads);
}

bool PhShapeRenderer2d::has(const PhShape2d &shape) const {
  return _impl->uploadedShape == &shape &&
         _impl->uploadedRevision == shape.revision;
}

PhRectf PhShapeRenderer2d::boundsOf(const PhShape2d &shape) const {
  return has(shape) ? _impl->uploadedBounds : shape.bounds();
}

void PhShapeRenderer2d::release() {
  _impl->vertices = {};
  _impl->indices = {};
  _impl->uploadedShape = nullptr;
  _impl->whiteTexture.reset();
  _impl->whiteSampler.reset();
}

bool PhShapeRenderer2d::prepare(const PhMaterial2d &material,
                                PhVertexLayout2d layout, PhBlendMode2d blend,
                                PhGpuTextureFormat colorFormat,
                                std::optional<PhGpuSampleCount> sampleCount) {
  const auto make = [&](PhGpuTextureFormat depthStencil) {
    return pipelineFor(material,
                       {layout, material.requiredBlendMode().value_or(blend),
                        colorFormat, samplesOf(sampleCount), depthStencil}) !=
           nullptr;
  };
  return make(PhGpuTextureFormat::Unknown) &&
         (sampleCount || make(PhVectorRenderer2d::stencilFormat()));
}

void PhShapeRenderer2d::dropShader(const std::string &shaderKey) {
  // Freed after the lock: the last of a pipeline is a call into the GPU.
  std::shared_ptr<ShaderPipelines> dropped;
  auto &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  if (auto it = cache.shaders.find(shaderKey); it != cache.shaders.end()) {
    dropped = std::move(it->second);
    cache.shaders.erase(it);
    ++cache.generation;
  }
}
