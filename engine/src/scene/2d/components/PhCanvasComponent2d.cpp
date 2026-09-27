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
#include "PhRenderTarget2d.hpp"
#include "PhScene2d.hpp"

struct PhCanvasComponent2d::Impl {
  PhColor backgroundColor{0.0f, 0.0f, 0.0f, 1.0f};

  // The master frame (node-sized). Its texture is shared so the zero-copy
  // output path can keep it alive while a sink presents it.
  PhRenderTarget2d target;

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

PhGpuTexture *PhCanvasComponent2d::getGpuTexture() const {
  return _impl->target.texture();
}
PhGpuSampler *PhCanvasComponent2d::getGpuSampler() const {
  return _impl->target.sampler();
}
std::shared_ptr<PhGpuTexture> PhCanvasComponent2d::getSharedGpuTexture() const {
  return _impl->target.sharedTexture();
}

std::shared_ptr<PhGpuTexture>
PhCanvasComponent2d::renderToTexture(int &outWidth, int &outHeight) {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;
  auto cb = gs->getDevice()->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return nullptr;
  if (!render(*cb) || !_impl->target.texture())
    return nullptr;
  // Present-only path: the texture write is consumed by a later main-thread
  // blit, which SDL serializes against this submission, so no wait is needed.
  cb->submit(/*waitForIdle=*/false);
  outWidth = _impl->target.width();
  outHeight = _impl->target.height();
  return _impl->target.sharedTexture();
}

void PhCanvasComponent2d::onStop() { _impl->target.reset(); }

bool PhCanvasComponent2d::render(PhGpuCommandBuffer &cb) {
  auto *node = getNode();
  if (!node)
    return false;

  // Render the master at most once per runtime step: the editor compositor and
  // any window output share it, and the scene state is fixed across a step. A
  // later consumer reuses the already-rendered master (SDL orders its read
  // after that write). Falls back to rendering when not driven by a runtime.
  auto *scene = dynamic_cast<PhScene2d *>(node->getScene());
  auto *texture = _impl->target.texture();
  if (scene && texture && texture->isValid() &&
      _impl->renderedEpoch == scene->renderEpoch())
    return true;

  const PhVector2f sz = node->size();
  if (!_impl->target.ensure(static_cast<int>(sz.x()), static_cast<int>(sz.y()),
                            /*mipmaps=*/true))
    return false;

  // The master is cleared to the background, so it is self-contained: content
  // composites over it, and external consumers present it as-is.
  std::vector<PhNode2d *> nodes;
  phCollectDrawNodes2d(node, nodes);
  if (!_impl->target.render(cb, *node, nodes, _impl->backgroundColor))
    return false;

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
