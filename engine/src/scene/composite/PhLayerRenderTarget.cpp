#include "scene/composite/PhLayerRenderTarget.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhTargetTerms.hpp"
#include "scene/PhScene.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/PhLayerPainter.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

PhGpuTextureFormat phLayerTargetFormat(const PhScene *scene) {
  switch (scene ? scene->colorMode() : PhSceneColorMode::Sdr) {
  case PhSceneColorMode::Hdr:
    return PhGpuTextureFormat::RGBA16F;
  case PhSceneColorMode::Sdr8:
    return PhGpuTextureFormat::RGBA8;
  default:
    return phSignalTargetFormat();
  }
}

PhColor phColorForTarget(const PhColor &color, PhGpuTextureFormat format) {
  if (!phHoldsLinearLight(format))
    return color;
  // The same 2.2 the shaders decode with (color2d.hlsli).
  auto decode = [](float v) { return std::pow(std::max(v, 0.0f), 2.2f); };
  return PhColor(decode(color.r), decode(color.g), decode(color.b), color.a);
}

namespace {

bool drawsOwnChildren(const PhLayer &node) {
  for (auto *c : node.eachComponent())
    if (c && c->isEnabled() && c->drawsChildren())
      return true;
  return false;
}

} // namespace

namespace {

void collectSubtree(PhLayer *node, std::vector<PhLayer *> &out) {
  if (!node->hasFlag(PhNodeFlag::HiddenInHierarchy))
    out.push_back(node);
  if (!drawsOwnChildren(*node))
    for (size_t i = 0; i < node->childCount(); ++i)
      phCollectDrawLayerSubtree(node->getChild(i), out);
}

} // namespace

bool phIsLayerOpen(const PhLayer &layer) {
  return std::ranges::any_of(layer.eachComponent(), [](const auto *component) {
    return component && component->isEnabled() && component->isOpen();
  });
}

void phCollectSourceLayers(PhLayer &source, std::vector<PhLayer *> &out) {
  phCollectDrawLayerSubtree(&source, out);
  if (out.empty() && !source.isShown()) {
    out.push_back(&source);
    phCollectDrawLayers(&source, out);
  }
}

void phCollectDrawLayerSubtree(PhLayer *node, std::vector<PhLayer *> &out) {
  if (!node || !node->isShown() ||
      node->getComponent<PhCanvasLayerComponent>() ||
      node->hasFlag(PhNodeFlag::EditorOnly))
    return;
  collectSubtree(node, out);
}

void phCollectEditorOnlyDrawLayers(PhLayer *root, std::vector<PhLayer *> &out) {
  if (!root || !root->isShown())
    return;
  if (root->hasFlag(PhNodeFlag::EditorOnly)) {
    collectSubtree(root, out);
    return;
  }
  for (size_t i = 0; i < root->childCount(); ++i)
    phCollectEditorOnlyDrawLayers(root->getChild(i), out);
}

void phCollectDrawLayers(PhLayer *parent, std::vector<PhLayer *> &out) {
  if (!parent)
    return;
  for (size_t i = 0; i < parent->childCount(); ++i)
    phCollectDrawLayerSubtree(parent->getChild(i), out);
  std::ranges::stable_partition(
      out, [](const PhLayer *node) { return !phIsLayerOpen(*node); });
}

struct PhLayerRenderTarget::Impl {
  // Shared so a consumer -- an output presenting the canvas -- keeps the frame
  // alive while it is shown.
  std::shared_ptr<PhGpuTexture> texture;     // resolved, sampled
  std::unique_ptr<PhGpuTexture> msaaTexture; // MSAA render target
  std::unique_ptr<PhGpuSampler> sampler;
  PhLayerPainter::Tools tools;
  int width = 0;
  int height = 0;
  bool mipmaps = false;
  PhGpuTextureFormat format = PhGpuTextureFormat::RGBA8;
};

PhLayerRenderTarget::PhLayerRenderTarget() : _impl(std::make_unique<Impl>()) {}
PhLayerRenderTarget::~PhLayerRenderTarget() = default;

PhGpuTexture *PhLayerRenderTarget::texture() const {
  return _impl->texture.get();
}
PhGpuSampler *PhLayerRenderTarget::sampler() const {
  return _impl->sampler.get();
}
std::shared_ptr<PhGpuTexture> PhLayerRenderTarget::sharedTexture() const {
  return _impl->texture;
}
PhGpuTextureFormat PhLayerRenderTarget::format() const { return _impl->format; }
int PhLayerRenderTarget::width() const { return _impl->width; }
int PhLayerRenderTarget::height() const { return _impl->height; }

void PhLayerRenderTarget::reset() {
  _impl->texture.reset();
  _impl->msaaTexture.reset();
  _impl->sampler.reset();
  _impl->width = 0;
  _impl->height = 0;
}

bool PhLayerRenderTarget::ensure(int w, int h, bool mipmaps,
                                 const PhColor &authoredClear,
                                 PhGpuTextureFormat format) {
  Impl &impl = *_impl;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device() || w <= 0 || h <= 0)
    return false;

  // Premultiplied, as what the layers are blended into is: a see-through
  // background is no brighter than how much of it there is.
  PhColor clear = phColorForTarget(authoredClear, format);
  clear.r *= clear.a;
  clear.g *= clear.a;
  clear.b *= clear.a;
  if (impl.texture && impl.texture->isValid() && impl.width == w &&
      impl.height == h && impl.mipmaps == mipmaps && impl.format == format &&
      impl.texture->clearColor() == clear)
    return true;

  reset();
  auto *dev = gs->device();

  auto tex = dev->newTexture();
  tex->setType(PhGpuTextureType::Texture2D);
  tex->setFormat(format);
  tex->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  tex->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
  tex->setMipLevels(mipmaps ? static_cast<uint32_t>(std::bit_width(
                                  static_cast<uint32_t>(std::max(w, h))))
                            : 1u);
  tex->setClearColor(clear);
  if (!tex->create())
    return false;

  // The same sample count every 2D pipeline is built for: the layers drawn in
  // here are the ones drawn into any other 2D target.
  const PhGpuSampleCount sampleCount = gs->msaaSampleCount();
  std::unique_ptr<PhGpuTexture> msaa;
  if (sampleCount != PhGpuSampleCount::Count1) {
    msaa = dev->newTexture();
    msaa->setType(PhGpuTextureType::Texture2D);
    msaa->setFormat(format);
    msaa->setUsage(PhGpuTextureUsage::ColorTarget);
    msaa->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    msaa->setMipLevels(1);
    msaa->setSampleCount(sampleCount);
    msaa->setClearColor(clear);
    if (!msaa->create())
      return false;
  }

  // Minification: trilinear via the mip chain. Magnification: nearest, so
  // individual pixels stay visible when zoomed in.
  auto sampler = dev->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Linear);
  sampler->setMagFilter(PhGpuSamplerFilter::Nearest);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return false;

  impl.texture = std::move(tex);
  impl.msaaTexture = std::move(msaa);
  impl.sampler = std::move(sampler);
  impl.width = w;
  impl.height = h;
  impl.mipmaps = mipmaps;
  impl.format = format;
  return true;
}

bool PhLayerRenderTarget::render(PhGpuCommandBuffer &cb, const PhLayer &frame,
                                 const std::vector<PhLayer *> &nodes,
                                 const PhLayerPainter::Covers *covers) {
  Impl &impl = *_impl;
  if (!impl.texture)
    return false;

  const int w = impl.width, h = impl.height;
  // Frame-local ortho: maps positions in the frame node's space to texture
  // NDC. The frame's origin sits at its pivot, so its rect is x in
  // [-pivot.x*w, (1-pivot.x)*w], y in [-pivot.y*h, (1-pivot.y)*h] (y up).
  // Pre-multiplied by inverse(frame world) so descendants, whose world
  // matrices include the frame, are placed relative to it.
  const PhVector2f piv = frame.pivot();
  PhMatrix4f local = PhMatrix4f::Zero();
  local(0, 0) = 2.0f / static_cast<float>(w);
  local(1, 1) = 2.0f / static_cast<float>(h);
  local(2, 2) = 1.0f;
  local(3, 3) = 1.0f;
  local(0, 3) = 2.0f * piv.x() - 1.0f;
  local(1, 3) = 2.0f * piv.y() - 1.0f;
  const PhMatrix4f ortho = local * frame.worldMatrix().inverse();

  if (!PhLayerPainter::draw(cb,
                            {impl.texture.get(), impl.msaaTexture.get(),
                             impl.texture->clearColor()},
                            ortho, nodes, impl.tools, covers))
    return false;

  if (impl.mipmaps)
    cb.generateMipmaps(*impl.texture);
  return true;
}
