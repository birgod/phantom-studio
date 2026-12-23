#include "scene/composite/PhLayerRenderTarget.hpp"

#include "PhEngine.hpp"
#include "core/PhStepProfile.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "scene/PhScene.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

PhGpuTextureFormat phLayerTargetFormat(const PhScene *scene) {
  return scene && scene->colorMode() == PhSceneColorMode::Hdr
             ? PhGpuTextureFormat::RGBA16F
             : PhGpuTextureFormat::RGBA8;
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
  for (auto *c : node.allComponents())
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

bool isOpen(const PhLayer *node) {
  return std::ranges::any_of(node->allComponents(), [](const auto *component) {
    return component && component->isEnabled() && component->isOpen();
  });
}

} // namespace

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
      out, [](const PhLayer *node) { return !isOpen(node); });
}

struct PhLayerRenderTarget::Impl {
  // Shared so a consumer -- an output presenting the canvas -- keeps the frame
  // alive while it is shown.
  std::shared_ptr<PhGpuTexture> texture;     // resolved, sampled
  std::unique_ptr<PhGpuTexture> msaaTexture; // MSAA render target
  std::unique_ptr<PhGpuSampler> sampler;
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
                                 const std::vector<PhLayer *> &nodes) {
  Impl &impl = *_impl;
  if (!impl.texture)
    return false;

  for (auto *n : nodes)
    for (auto *comp : n->allComponents())
      if (comp->isEnabled()) {
        PhStepProfile::Work work(*comp, PhStepWork::Drawing);
        comp->renderOffscreen2d(cb);
      }

  PhGpuColorTargetInfo colorTarget;
  if (impl.msaaTexture) {
    colorTarget.texture = impl.msaaTexture.get();
    colorTarget.resolveTexture = impl.texture.get();
  } else {
    colorTarget.texture = impl.texture.get();
  }
  colorTarget.clearColor = impl.texture->clearColor();
  colorTarget.clear = true;
  colorTarget.store = true;
  // Cycle the resolved texture: a window output reads last frame's while this
  // renders the next one, so a fresh backing avoids stalling this write on that
  // in-flight read (write-after-read backpressure that periodically dipped
  // scene FPS). cycle also covers the non-MSAA case where the resolved texture
  // is the color target itself.
  colorTarget.cycle = true;
  colorTarget.cycleResolveTexture = true;

  if (!cb.beginRenderPass(&colorTarget, 1, nullptr))
    return false;

  const int w = impl.width, h = impl.height;
  cb.setViewport({0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h)});
  cb.setScissor({0, 0, w, h});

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

  for (auto *n : nodes)
    for (auto *comp : n->allComponents())
      if (comp->isEnabled()) {
        PhStepProfile::Work work(*comp, PhStepWork::Drawing);
        comp->render2d(cb, ortho, impl.format);
      }

  cb.endRenderPass();

  if (impl.mipmaps)
    cb.generateMipmaps(*impl.texture);
  return true;
}
