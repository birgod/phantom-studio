#include "scene/composite/components/PhCanvasLayerComponent.hpp"

#include "PhEngine.hpp"
#include "core/PhImage.hpp"
#include "core/PhStepProfile.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhColorConvertBlit.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhCanvasFinish.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

struct PhCanvasLayerComponent::Impl {
  PhColor backgroundColor{0.0f, 0.0f, 0.0f, 1.0f};

  // The master frame (node-sized). Its texture is shared so the zero-copy
  // output path can keep it alive while a sink presents it.
  PhLayerRenderTarget target;
  // The effects and the glow on this node.
  PhCanvasFinish finish;

  // Scene render epoch the master was last rendered at (per-step dedupe).
  uint64_t renderedEpoch = 0;

  // Claimed while the canvas is loaded: a target that is not enabled has no
  // colour target to copy into.
  PhRef<PhRenderTextureResource> targetTexture;
  bool loaded = false;
  // What the target was last given: which texture, at which version (bumped
  // whenever its colour target is rebuilt), and whether the master has been
  // redrawn since. Any of them changing means the copy is owed again.
  const PhRenderTextureResource *writtenTexture = nullptr;
  uint64_t writtenVersion = 0;
  bool frameChanged = true;
  // What the copy samples the frame with when it has to convert its colours.
  std::unique_ptr<PhGpuSampler> sampler;
};

PhCanvasLayerComponent::PhCanvasLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhCanvasLayerComponent::~PhCanvasLayerComponent() = default;

void PhCanvasLayerComponent::setBackgroundColor(const PhColor &color) {
  if (_impl->backgroundColor == color)
    return;
  _impl->backgroundColor = color;
  notifyPropertyChanged("backgroundColor");
}
PhColor PhCanvasLayerComponent::backgroundColor() const {
  return _impl->backgroundColor;
}

PhVector2f PhCanvasLayerComponent::preferredLayerSize() const {
  return {1920.0f, 1080.0f};
}

void PhCanvasLayerComponent::setTargetTexture(
    PhRef<PhRenderTextureResource> texture) {
  if (_impl->targetTexture.shared() == texture.shared())
    return;
  _impl->targetTexture = texture.shared();
  _impl->writtenTexture = nullptr;
  notifyPropertyChanged("targetTexture");
}

PhRef<PhRenderTextureResource> PhCanvasLayerComponent::targetTexture() const {
  return _impl->targetTexture.shared();
}

void PhCanvasLayerComponent::writeTargetTexture(PhGpuCommandBuffer &cb) {
  auto *texture = _impl->targetTexture.get();
  PhGpuTexture *frame = _impl->target.texture();
  if (!texture || !frame || !frame->isValid())
    return;

  // Settings the texture was given since the last frame take effect here,
  // before its colour target is fetched (see syncTargets).
  texture->syncTargets();
  PhGpuTexture *color = texture->colorTarget();
  if (!color || !color->isValid())
    return;
  if (!_impl->frameChanged && _impl->writtenTexture == texture &&
      _impl->writtenVersion == texture->version())
    return;

  // The whole frame onto the whole texture: a texture is addressed 0..1
  // whatever its size, so stretching is what keeps the canvas filling it. The
  // blit also converts to the texture's format. It covers every pixel, so the
  // clear is only ever to the colour the texture was built to clear to -- any
  // other makes Direct3D 12 take the slow clear (and its debug layer say so)
  // every frame.
  //
  // A blit converts the format but not what it holds: between linear light
  // and a signal (an HDR canvas into an RGBA8 texture, or the other way) the
  // colours are converted on the way. So is a canvas that can be seen through:
  // it is premultiplied, and a texture is read as a straight picture.
  if (_impl->backgroundColor.a < 1.0f ||
      phHoldsLinearLight(frame->format()) !=
          phHoldsLinearLight(color->format())) {
    if (!_impl->sampler)
      _impl->sampler = PhColorConvertBlit::newSampler();
    if (!_impl->sampler ||
        !PhColorConvertBlit::draw(cb, *frame, *_impl->sampler, *color,
                                  /*straight=*/true))
      return;
  } else {
    cb.blitTexture(*frame, *color, 0, 0, static_cast<int>(color->width()),
                   static_cast<int>(color->height()), color->clearColor());
  }
  texture->generateMipmaps(cb);
  // A copy: the same picture, from the same place.
  color->setContentStamp(frame->contentStamp());
  _impl->writtenTexture = texture;
  _impl->writtenVersion = texture->version();
  _impl->frameChanged = false;
}

void PhCanvasLayerComponent::onLoad() { _impl->loaded = true; }

void PhCanvasLayerComponent::onUnload() {
  _impl->loaded = false;
  _impl->writtenTexture = nullptr;
}

PhGpuTexture *PhCanvasLayerComponent::gpuTexture() const {
  return _impl->target.texture();
}
PhGpuSampler *PhCanvasLayerComponent::gpuSampler() const {
  return _impl->target.sampler();
}
std::shared_ptr<PhGpuTexture> PhCanvasLayerComponent::sharedGpuTexture() const {
  return _impl->target.sharedTexture();
}

std::shared_ptr<PhGpuTexture>
PhCanvasLayerComponent::renderToTexture(int &outWidth, int &outHeight) {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  auto cb = gs->device()->acquireCommandBuffer();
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

void PhCanvasLayerComponent::onStop() {
  _impl->target.reset();
  _impl->finish.reset();
  _impl->sampler.reset();
}

bool PhCanvasLayerComponent::render(PhGpuCommandBuffer &cb) {
  auto *node = layer();
  if (!node)
    return false;

  // Render the master at most once per runtime step: the editor compositor and
  // any window output share it, and the scene state is fixed across a step. A
  // later consumer reuses the already-rendered master (SDL orders its read
  // after that write). Falls back to rendering when not driven by a runtime.
  auto *scene = dynamic_cast<PhSceneComposite *>(node->scene());
  auto *texture = _impl->target.texture();
  if (scene && texture && texture->isValid() &&
      _impl->renderedEpoch == scene->renderEpoch()) {
    // Already drawn this step; the target may still be owed it.
    writeTargetTexture(cb);
    return true;
  }

  // The master is cleared to the background, so it is self-contained: content
  // composites over it, and external consumers present it as-is. Linear light
  // in an HDR scene (phLayerTargetFormat), which whoever shows it converts.
  const PhVector2f sz = node->size();
  if (!_impl->target.ensure(static_cast<int>(sz.x()), static_cast<int>(sz.y()),
                            /*mipmaps=*/true, _impl->backgroundColor,
                            phLayerTargetFormat(node->scene())))
    return false;

  PhStepProfile::Work work(*this, PhStepWork::Drawing);
  std::vector<PhLayer *> nodes;
  phCollectDrawLayers(node, nodes);
  if (!_impl->finish.render(cb, *node, nodes, _impl->backgroundColor,
                            _impl->target))
    return false;

  // Where this frame began: the oldest picture it shows from elsewhere -- a
  // camera, another canvas -- or itself when it shows none. What the output
  // statistics follow from screen back to source.
  PhFrameStamp oldest;
  for (auto *drawn : nodes)
    if (auto *provider = drawn->getEnabledComponent<PhTextureProvider2d>())
      if (auto *resource = provider->providedTexture())
        if (auto *gpu = resource->gpuTexture()) {
          const PhFrameStamp stamp = gpu->contentStamp();
          if (stamp.isValid() &&
              (!oldest.isValid() || stamp.originTimeNs < oldest.originTimeNs))
            oldest = stamp;
        }
  const std::string sceneId = scene ? scene->id() : std::string{};
  _impl->target.texture()->setContentStamp(PhFrameStamp::drawnFrom(
      sceneId, PhSceneBoard::stepCount(sceneId), oldest));

  if (scene)
    _impl->renderedEpoch = scene->renderEpoch();
  _impl->frameChanged = true;
  writeTargetTexture(cb);
  return true;
}

PH_REGISTRATION {
  PhType<PhCanvasLayerComponent>("CanvasLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Canvas")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::Unique)
      .property("backgroundColor", &PhCanvasLayerComponent::backgroundColor,
                &PhCanvasLayerComponent::setBackgroundColor)
      .property("targetTexture", &PhCanvasLayerComponent::targetTexture,
                &PhCanvasLayerComponent::setTargetTexture);
}
