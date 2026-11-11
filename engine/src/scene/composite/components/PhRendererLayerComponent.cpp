#include "PhRendererLayerComponent.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhLayer.hpp"
#include "PhMaterial2d.hpp"
#include "PhMaterialProvider2d.hpp"
#include "PhReflection.hpp"
#include "PhSceneComposite.hpp"
#include "PhShape2d.hpp"
#include "PhShapeProvider2d.hpp"
#include "PhSpriteMaterial2d.hpp"
#include "PhTextureProvider2d.hpp"
#include "PhTextureResource.hpp"
#include <cstring>
#include <string>
#include <unordered_map>

namespace {
struct VertUniform {
  float mvp[16];
};
} // namespace

struct PhRendererLayerComponent::Impl {
  PhSpriteMaterial2d defaultMaterial;   // used when no material provider
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f}; // universal colour modulation
  BlendMode blendMode = BlendMode::Normal;
  PhShape2d defaultShape = PhShape2d::rect();

  struct Pipeline {
    std::unique_ptr<PhGpuShader> shader;
    std::shared_ptr<PhGpuPipeline> pipeline;
  };
  std::unordered_map<std::string, Pipeline> pipelines;

  // Dynamic geometry buffers (re-uploaded when the shape or flip changes).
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
                                PhVertexLayout2d layout, BlendMode blend);
  // Upload `shape`, mirroring UVs of PosUV geometry per flipH/flipV and then
  // squeezing them into `source` (the crop), so both apply to any shape (rect
  // or warp), not just the default rect. Flip first: a crop names part of the
  // picture, and a flip mirrors that part rather than choosing another.
  bool uploadShape(const PhShape2d &shape, bool flipH, bool flipV,
                   const PhRectf &source);
  bool ensureWhite();
};

PhGpuPipeline *PhRendererLayerComponent::Impl::ensurePipeline(
    const PhMaterial2d &mat, PhVertexLayout2d layout, BlendMode blend) {
  const char *layoutTag = layout == PhVertexLayout2d::PosUV      ? "/uv"
                          : layout == PhVertexLayout2d::PosAlpha ? "/alpha"
                                                                 : "/pos";
  const char *blendTag = blend == BlendMode::Additive   ? "/add"
                         : blend == BlendMode::Multiply ? "/mul"
                                                        : "/over";
  std::string key = std::string(mat.shaderKey()) + layoutTag + blendTag;
  if (auto it = pipelines.find(key); it != pipelines.end())
    return it->second.pipeline.get();

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile(mat.vertShaderPath()) ||
      !shader->loadFragmentBytecodeFromFile(mat.fragShaderPath()))
    return nullptr;
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount((mat.usesTexture() ? 1 : 0) +
                                  (mat.lookupTexture() ? 1 : 0));
  shader->setFragmentUniformBufferCount(1);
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

  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
  desc.sampleCount = gs->getMsaaSampleCount();
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = PhGpuTextureFormat::Unknown;
  desc.blendEnable = true;
  desc.colorBlendOp = PhGpuBlendOp::Add;
  desc.alphaBlendOp = PhGpuBlendOp::Add;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  if (blend == BlendMode::Additive) {
    // Opaque content sums exactly (SrcAlpha == One), so overlapping layers add
    // up the way projected light does; alpha below 1 still fades the addition.
    desc.dstColorBlendFactor = PhGpuBlendFactor::One;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
  } else if (blend == BlendMode::Multiply) {
    // dst * src, with nothing of src added. What is underneath is what gets
    // shaped -- an edge-blend ramp dims the finished image rather than drawing
    // anything of its own. Alpha is left alone: the surface keeps its coverage.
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

  Pipeline entry;
  entry.shader = std::move(shader);
  entry.pipeline = std::move(pipeline);
  auto *raw = entry.pipeline.get();
  pipelines.emplace(std::move(key), std::move(entry));
  return raw;
}

bool PhRendererLayerComponent::Impl::uploadShape(const PhShape2d &shape,
                                                 bool flipH, bool flipV,
                                                 const PhRectf &source) {
  if (uploadedShape == &shape && uploadedRevision == shape.revision &&
      uploadedFlipH == flipH && uploadedFlipV == flipV &&
      uploadedSource == source && vertexBuffer && indexBuffer)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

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

bool PhRendererLayerComponent::Impl::ensureWhite() {
  if (whiteTexture && whiteTexture->isValid())
    return true;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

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

PhRendererLayerComponent::PhRendererLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhRendererLayerComponent::~PhRendererLayerComponent() = default;

void PhRendererLayerComponent::setTint(const PhColor &tint) {
  if (_impl->tint == tint)
    return;
  _impl->tint = tint;
  notifyPropertyChanged("tint");
}
PhColor PhRendererLayerComponent::getTint() const { return _impl->tint; }

void PhRendererLayerComponent::setBlendMode(BlendMode mode) {
  if (_impl->blendMode == mode)
    return;
  _impl->blendMode = mode;
  notifyPropertyChanged("blendMode");
}
PhRendererLayerComponent::BlendMode
PhRendererLayerComponent::getBlendMode() const {
  return _impl->blendMode;
}

PhVector2f PhRendererLayerComponent::preferredLayerSize() const {
  auto *node = getLayer();
  auto *parent = node ? node->getParent() : nullptr;
  return parent ? parent->size() : PhVector2f{0.0f, 0.0f};
}

bool PhRendererLayerComponent::hasLiveContent() const {
  auto *node = getLayer();
  if (!node)
    return false;
  auto *tp = node->getEnabledComponent<PhTextureProvider2d>();
  auto *tex = tp ? tp->texture() : nullptr;
  return tex && tex->isLive();
}

void PhRendererLayerComponent::onUpdateContent() {
  auto *node = getLayer();
  if (!node)
    return;
  auto *tp = node->getEnabledComponent<PhTextureProvider2d>();
  auto *tex = tp ? tp->texture() : nullptr;
  if (!tex)
    return;
  tex->update();

  // Take the content's size -- the first time it is known, and again whenever
  // it becomes something else (a different movie, a camera that renegotiated).
  //
  // Only while nobody has chosen a size. That is what stops it fighting a hand
  // resize, and what stops it overwriting a restored scene when the media
  // finally loads a second after the file opened.
  //
  // The cropped size, so a crop keeps the picture's scale: the whole frame at
  // that size would stretch what is left of it.
  auto *gpu = tex->getGpuTexture();
  if (!gpu || !gpu->isValid())
    return;
  const PhRectf source = tp->sourceRect();
  const PhVector2f content{static_cast<float>(gpu->width()) * source.width(),
                           static_cast<float>(gpu->height()) * source.height()};
  if (content.x() > 0.0f && content.y() > 0.0f)
    node->setSizeIfUnauthored(content);
}

void PhRendererLayerComponent::render2d(PhGpuCommandBuffer &cb,
                                        const PhMatrix4f &ortho) {
  auto *node = getLayer();
  if (!node)
    return;

  auto *tp = node->getEnabledComponent<PhTextureProvider2d>();

  // A shape provider with nothing to draw draws nothing -- a text with no font
  // yet, a vector shape with no points. Only a renderer with no provider at all
  // is the plain quad; filling it in for an empty shape put a solid block where
  // the text was going to be.
  auto *sp = node->getEnabledComponent<PhShapeProvider2d>();
  const PhShape2d *shape = sp ? sp->shape() : &_impl->defaultShape;
  if (!shape || shape->empty())
    return;

  auto *mp = node->getEnabledComponent<PhMaterialProvider2d>();
  PhMaterial2d *material =
      (mp && mp->material()) ? mp->material() : &_impl->defaultMaterial;
  PhTextureResource *tex = material->textureResource();
  const bool materialTexture = tex != nullptr;
  if (!tex)
    tex = tp ? tp->texture() : nullptr;

  // Flip belongs to an authored texture source. Generated material data has
  // its own UV convention and must not inherit a neighbouring source's flip.
  const bool fh = !materialTexture && tp && tp->flipHorizontal();
  const bool fv = !materialTexture && tp && tp->flipVertical();
  const PhRectf source = !materialTexture && tp
                             ? tp->sourceRect()
                             : PhRectf(0.0f, 0.0f, 1.0f, 1.0f);

  // A source with no picture yet draws nothing. Only a renderer with no source
  // at all falls back to its tint alone.
  const bool sampled = tex && material->usesTexture();
  PhGpuTexture *gpuTexture = sampled ? tex->getGpuTexture() : nullptr;
  PhGpuSampler *gpuSampler = sampled ? tex->getGpuSampler() : nullptr;
  const bool hasTexture = gpuTexture && gpuTexture->isValid() && gpuSampler &&
                          gpuSampler->isValid();
  if (!hasTexture && tp && material->showsSourceTexture())
    return;

  // A material that only works one way says so, and that wins over the
  // authored mode: the alternative is a layer that silently paints over the
  // show because nobody set the mode it needed.
  const BlendMode blend =
      material->requiredBlendMode().value_or(_impl->blendMode);
  auto *pipeline = _impl->ensurePipeline(*material, shape->layout, blend);
  if (!pipeline)
    return;
  // Asked for before anything is bound: a pipeline that declares the sampler
  // cannot be drawn with it missing, so a table that is not there is a draw
  // that does not happen.
  PhTextureResource *lookup = material->lookupTexture();
  PhGpuTexture *lookupTexture = lookup ? lookup->getGpuTexture() : nullptr;
  PhGpuSampler *lookupSampler = lookup ? lookup->getGpuSampler() : nullptr;
  if (lookup && (!lookupTexture || !lookupTexture->isValid() ||
                 !lookupSampler || !lookupSampler->isValid()))
    return;
  if (!_impl->uploadShape(*shape, fh, fv, source))
    return;

  PhMatrix4f mvp = ortho * node->getRenderMatrix();
  // A letterboxed source fills only part of the default rect. A shape
  // provider's geometry is its own, as its UVs are (see the flips above).
  if (!sp && !materialTexture && tp) {
    const PhRectf content = tp->contentRect();
    PhMatrix4f place = PhMatrix4f::Identity();
    place(0, 0) = content.width();
    place(1, 1) = content.height();
    place(0, 3) = content.x();
    place(1, 3) = content.y();
    mvp = mvp * place;
  }

  cb.bindGraphicsPipeline(*pipeline);
  cb.bindVertexBuffer(0, *_impl->vertexBuffer, 0);
  cb.bindIndexBuffer(*_impl->indexBuffer, 0, false); // 32-bit indices

  VertUniform vert{};
  std::memcpy(vert.mvp, mvp.data(), sizeof(float) * 16);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&vert), sizeof(vert)));

  if (material->usesTexture()) {
    PhGpuTexture *g = gpuTexture;
    PhGpuSampler *s = gpuSampler;
    if (!hasTexture && _impl->ensureWhite()) {
      g = _impl->whiteTexture.get();
      s = _impl->whiteSampler.get();
    }
    if (g && s)
      cb.bindFragmentSampler(0, *g, *s);
  }
  if (lookup)
    cb.bindFragmentSampler(1, *lookupTexture, *lookupSampler);

  const float opacity = node->opacity();
  cb.pushFragmentUniformData(
      0, material->fragmentUniform(opacity, hasTexture, _impl->tint));

  cb.drawIndexed(shape->indexCount(), 1, 0, 0, 0);
}

void PhRendererLayerComponent::onStop() {
  _impl->pipelines.clear();
  _impl->vertexBuffer.reset();
  _impl->indexBuffer.reset();
  _impl->vertexCapacity = 0;
  _impl->indexCapacity = 0;
  _impl->uploadedShape = nullptr;
  _impl->whiteTexture.reset();
  _impl->whiteSampler.reset();
}

PH_REGISTRATION {
  PhType<PhRendererLayerComponent>("RendererLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Renderer")
      .type_meta(PhMeta::PresetCategory, "Composite")
      .type_meta(PhMeta::Unique, true)
      .property(
          "tint", [](const PhRendererLayerComponent &r) { return r.getTint(); },
          [](PhRendererLayerComponent &r, const PhColor &v) { r.setTint(v); })
      .begin_enum<PhRendererLayerComponent::BlendMode>("Renderer2dBlendMode")
      .value("Normal", PhRendererLayerComponent::BlendMode::Normal)
      .value("Additive", PhRendererLayerComponent::BlendMode::Additive)
      .value("Multiply", PhRendererLayerComponent::BlendMode::Multiply)
      .end_enum()
      .property(
          "blendMode",
          [](const PhRendererLayerComponent &r) {
            return static_cast<int>(r.getBlendMode());
          },
          [](PhRendererLayerComponent &r, int v) {
            r.setBlendMode(static_cast<PhRendererLayerComponent::BlendMode>(v));
          })
      .meta(PhMeta::Enum, "Renderer2dBlendMode");
}
