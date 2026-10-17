#include "PhRenderTarget2d.hpp"
#include "PhCanvasComponent2d.hpp"
#include "PhComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhNode2d.hpp"
#include <algorithm>
#include <bit>

namespace {

bool drawsOwnChildren(const PhNode2d &node) {
  for (auto *c : node.getAllComponents())
    if (c && c->isEnabled() && c->drawsChildren())
      return true;
  return false;
}

} // namespace

namespace {

void collectSubtree(PhNode2d *node, std::vector<PhNode2d *> &out) {
  if (!node->hasFlag(PhNode2dFlag::HiddenInHierarchy))
    out.push_back(node);
  if (!drawsOwnChildren(*node))
    phCollectDrawNodes2d(node, out);
}

} // namespace

void phCollectDrawSubtree2d(PhNode2d *node, std::vector<PhNode2d *> &out) {
  if (!node || !node->isShown() || node->getComponent<PhCanvasComponent2d>() ||
      node->hasFlag(PhNode2dFlag::EditorOnly))
    return;
  collectSubtree(node, out);
}

void phCollectEditorOnlyDrawNodes2d(PhNode2d *root,
                                    std::vector<PhNode2d *> &out) {
  if (!root || !root->isShown())
    return;
  if (root->hasFlag(PhNode2dFlag::EditorOnly)) {
    collectSubtree(root, out);
    return;
  }
  for (size_t i = 0; i < root->getChildCount(); ++i)
    phCollectEditorOnlyDrawNodes2d(root->getChild(i), out);
}

void phCollectDrawNodes2d(PhNode2d *parent, std::vector<PhNode2d *> &out) {
  if (!parent)
    return;
  for (size_t i = 0; i < parent->getChildCount(); ++i)
    phCollectDrawSubtree2d(parent->getChild(i), out);
}

struct PhRenderTarget2d::Impl {
  // Shared so a consumer -- an output presenting the canvas -- keeps the frame
  // alive while it is shown.
  std::shared_ptr<PhGpuTexture> texture;     // resolved, sampled
  std::unique_ptr<PhGpuTexture> msaaTexture; // MSAA render target
  std::unique_ptr<PhGpuSampler> sampler;
  int width = 0;
  int height = 0;
  bool mipmaps = false;
};

PhRenderTarget2d::PhRenderTarget2d() : _impl(std::make_unique<Impl>()) {}
PhRenderTarget2d::~PhRenderTarget2d() = default;

PhGpuTexture *PhRenderTarget2d::texture() const { return _impl->texture.get(); }
PhGpuSampler *PhRenderTarget2d::sampler() const { return _impl->sampler.get(); }
std::shared_ptr<PhGpuTexture> PhRenderTarget2d::sharedTexture() const {
  return _impl->texture;
}
int PhRenderTarget2d::width() const { return _impl->width; }
int PhRenderTarget2d::height() const { return _impl->height; }

void PhRenderTarget2d::reset() {
  _impl->texture.reset();
  _impl->msaaTexture.reset();
  _impl->sampler.reset();
  _impl->width = 0;
  _impl->height = 0;
}

bool PhRenderTarget2d::ensure(int w, int h, bool mipmaps,
                              const PhColor &clear) {
  Impl &impl = *_impl;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice() || w <= 0 || h <= 0)
    return false;

  if (impl.texture && impl.texture->isValid() && impl.width == w &&
      impl.height == h && impl.mipmaps == mipmaps &&
      impl.texture->clearColor() == clear)
    return true;

  reset();
  auto *dev = gs->getDevice();

  auto tex = dev->newTexture();
  tex->setType(PhGpuTextureType::Texture2D);
  tex->setFormat(PhGpuTextureFormat::RGBA8);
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
  const PhGpuSampleCount sampleCount = gs->getMsaaSampleCount();
  std::unique_ptr<PhGpuTexture> msaa;
  if (sampleCount != PhGpuSampleCount::Count1) {
    msaa = dev->newTexture();
    msaa->setType(PhGpuTextureType::Texture2D);
    msaa->setFormat(PhGpuTextureFormat::RGBA8);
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
  return true;
}

bool PhRenderTarget2d::render(PhGpuCommandBuffer &cb, const PhNode2d &frame,
                              const std::vector<PhNode2d *> &nodes) {
  Impl &impl = *_impl;
  if (!impl.texture)
    return false;

  for (auto *n : nodes)
    for (auto *comp : n->getAllComponents())
      if (comp->isEnabled())
        comp->renderOffscreen2d(cb);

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
  const PhMatrix4f ortho = local * frame.getWorldMatrix().inverse();

  for (auto *n : nodes)
    for (auto *comp : n->getAllComponents())
      if (comp->isEnabled())
        comp->render2d(cb, ortho);

  cb.endRenderPass();

  if (impl.mipmaps)
    cb.generateMipmaps(*impl.texture);
  return true;
}
