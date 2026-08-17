#include "PhCanvasComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhScene2d.hpp"
#include <algorithm>
#include <bit>

struct PhCanvasComponent2d::Impl {
  PhColor backgroundColor{0.0f, 0.0f, 0.0f, 1.0f};

  // Master frame render target (Sampler | ColorTarget, node-sized). Shared so
  // the zero-copy output path can keep it alive while a sink presents it.
  std::shared_ptr<PhGpuTexture> texture;     // resolved, sampled
  std::unique_ptr<PhGpuTexture> msaaTexture; // MSAA render target
  std::unique_ptr<PhGpuSampler> sampler;
  int width = 0;
  int height = 0;
  PhGpuTextureFormat format = PhGpuTextureFormat::RGBA8;

  // Scene render epoch the master was last rendered at (per-step dedupe).
  uint64_t renderedEpoch = 0;
};

PhCanvasComponent2d::PhCanvasComponent2d() : _impl(std::make_unique<Impl>()) {}
PhCanvasComponent2d::~PhCanvasComponent2d() = default;

void PhCanvasComponent2d::setBackgroundColor(const PhColor &color) {
  if (_impl->backgroundColor == color)
    return;
  _impl->backgroundColor = color;
  notifyPropertyChanged("backgroundColor");
}
PhColor PhCanvasComponent2d::getBackgroundColor() const {
  return _impl->backgroundColor;
}

PhVector2f PhCanvasComponent2d::preferredNodeSize() const {
  return {1920.0f, 1080.0f};
}

PhGpuTextureFormat PhCanvasComponent2d::surfaceFormat() const {
  return PhGpuTextureFormat::RGBA8;
}

PhGpuTexture *PhCanvasComponent2d::getGpuTexture() const {
  return _impl->texture.get();
}
PhGpuSampler *PhCanvasComponent2d::getGpuSampler() const {
  return _impl->sampler.get();
}
std::shared_ptr<PhGpuTexture> PhCanvasComponent2d::getSharedGpuTexture() const {
  return _impl->texture;
}

std::shared_ptr<PhGpuTexture>
PhCanvasComponent2d::renderToTexture(int &outWidth, int &outHeight) {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;
  auto cb = gs->getDevice()->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return nullptr;
  if (!render(*cb) || !_impl->texture)
    return nullptr;
  // Present-only path: the texture write is consumed by a later main-thread
  // blit, which SDL serializes against this submission, so no wait is needed.
  cb->submit(/*waitForIdle=*/false);
  outWidth = _impl->width;
  outHeight = _impl->height;
  return _impl->texture;
}

void PhCanvasComponent2d::onStop() {
  _impl->texture.reset();
  _impl->msaaTexture.reset();
  _impl->sampler.reset();
  _impl->width = 0;
  _impl->height = 0;
}

namespace {
// Flatten the canvas content subtree into back-to-front draw order: each node
// is emitted before its children (children render on top), siblings draw in
// hierarchy order (topmost in front). Nested canvases are not descended into;
// they own their own master frame.
void collectContent(PhNode2d *parent, std::vector<PhNode2d *> &out) {
  if (!parent)
    return;
  for (size_t i = parent->getChildCount(); i-- > 0;) {
    auto *c = parent->getChild(i);
    if (!c || !c->isActive())
      continue;
    if (c->getComponent<PhCanvasComponent2d>())
      continue;
    if (!c->hasFlag(PhNode2dFlag::HiddenInHierarchy))
      out.push_back(c);
    collectContent(c, out);
  }
}
} // namespace

bool PhCanvasComponent2d::ensureGpu(int w, int h) {
  Impl &impl = *_impl;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice() || w <= 0 || h <= 0)
    return false;

  const PhGpuTextureFormat format = surfaceFormat();
  if (impl.texture && impl.texture->isValid() && impl.width == w &&
      impl.height == h && impl.format == format)
    return true;

  impl.texture.reset();
  impl.msaaTexture.reset();
  impl.sampler.reset();
  impl.width = 0;
  impl.height = 0;

  auto *dev = gs->getDevice();

  auto tex = dev->newTexture();
  tex->setType(PhGpuTextureType::Texture2D);
  tex->setFormat(format);
  tex->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  tex->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
  // Full mip chain: regenerated after each pass so minified (zoomed-out)
  // sampling stays clean.
  tex->setMipLevels(static_cast<uint32_t>(
      std::bit_width(static_cast<uint32_t>(std::max(w, h)))));
  if (!tex->create())
    return false;

  const PhGpuSampleCount sampleCount = gs->getMsaaSampleCount();
  std::unique_ptr<PhGpuTexture> msaa;
  if (sampleCount != PhGpuSampleCount::Count1) {
    msaa = dev->newTexture();
    msaa->setType(PhGpuTextureType::Texture2D);
    msaa->setFormat(format);
    msaa->setUsage(PhGpuTextureUsage::ColorTarget);
    msaa->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    msaa->setMipLevels(1);
    msaa->setSampleCount(sampleCount);
    if (!msaa->create())
      return false;
  }

  // Minification: trilinear via the mip chain. Magnification: nearest, so
  // individual canvas pixels stay visible when zoomed in.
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
  impl.format = format;
  return true;
}

bool PhCanvasComponent2d::render(PhGpuCommandBuffer &cb) {
  auto *node = getNode();
  if (!node)
    return false;

  // Render the master at most once per runtime step: the editor compositor and
  // any window output share it, and the scene state is fixed across a step. A
  // later consumer reuses the already-rendered master (SDL orders its read
  // after that write). Falls back to rendering when not driven by a runtime.
  auto *scene = dynamic_cast<PhScene2d *>(node->getScene());
  if (scene && _impl->texture && _impl->texture->isValid() &&
      _impl->renderedEpoch == scene->renderEpoch())
    return true;

  const PhVector2f sz = node->size();
  const int w = static_cast<int>(sz.x());
  const int h = static_cast<int>(sz.y());
  if (!ensureGpu(w, h))
    return false;

  PhGpuColorTargetInfo colorTarget;
  if (_impl->msaaTexture) {
    colorTarget.texture = _impl->msaaTexture.get();
    colorTarget.resolveTexture = _impl->texture.get();
  } else {
    colorTarget.texture = _impl->texture.get();
  }
  // Clear to the background color so the master texture is self-contained
  // (content composites over it; external consumers present it as-is).
  colorTarget.clearColor = _impl->backgroundColor;
  colorTarget.clear = true;
  colorTarget.store = true;
  // Cycle the master (resolve) texture: a window output reads last frame's
  // master on the main thread while this renders the next one, so a fresh
  // backing avoids stalling this write on that in-flight read (write-after-read
  // backpressure that periodically dipped scene FPS). cycle also covers the
  // non-MSAA case where the master is the color target itself.
  colorTarget.cycle = true;
  colorTarget.cycleResolveTexture = true;

  if (!cb.beginRenderPass(&colorTarget, 1, nullptr))
    return false;

  cb.setViewport({0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h)});
  cb.setScissor({0, 0, w, h});

  // Canvas-local ortho: maps content positions (in the canvas node frame) to
  // texture NDC. The node frame origin sits at its pivot; the canvas rect is
  // x in [-pivot.x*w, (1-pivot.x)*w], y in [-pivot.y*h, (1-pivot.y)*h] (y up).
  // Pre-multiplied by inverse(node world) so descendants (whose world matrices
  // include the canvas frame) are placed relative to the canvas.
  const PhVector2f piv = node->pivot();
  PhMatrix4f local = PhMatrix4f::Zero();
  local(0, 0) = 2.0f / static_cast<float>(w);
  local(1, 1) = 2.0f / static_cast<float>(h);
  local(2, 2) = 1.0f;
  local(3, 3) = 1.0f;
  local(0, 3) = 2.0f * piv.x() - 1.0f;
  local(1, 3) = 2.0f * piv.y() - 1.0f;
  PhMatrix4f ortho = local * node->getWorldMatrix().inverse();

  // Tell the children what they are drawing into, and put it back afterwards:
  // a nested render (the viewport's own target, another canvas) is a different
  // surface, and a pipeline built for the wrong one is incompatible.
  const PhGpuTextureFormat outerFormat =
      scene ? scene->currentSurfaceFormat() : PhGpuTextureFormat::RGBA8;
  if (scene)
    scene->setCurrentSurfaceFormat(surfaceFormat());

  std::vector<PhNode2d *> nodes;
  collectContent(node, nodes);
  for (auto *n : nodes)
    for (auto *comp : n->getAllComponents())
      comp->render2d(cb, ortho);

  if (scene)
    scene->setCurrentSurfaceFormat(outerFormat);

  cb.endRenderPass();

  cb.generateMipmaps(*_impl->texture);
  if (scene)
    _impl->renderedEpoch = scene->renderEpoch();
  return true;
}

PH_REGISTRATION {
  PhType<PhCanvasComponent2d>("CanvasComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Canvas")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::Unique, true)
      .property(
          "backgroundColor",
          [](const PhCanvasComponent2d &c) { return c.getBackgroundColor(); },
          [](PhCanvasComponent2d &c, const PhColor &v) {
            c.setBackgroundColor(v);
          });
}
