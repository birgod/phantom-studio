#include "PhRenderTextureResource.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhPostProcessChain.hpp"
#include "PhReflection.hpp"
#include <cmath>

namespace {

// The clear colour is authored in display space and the scene target is
// linear; see PhScene3dRenderer.
PhColor toLinear(const PhColor &c) {
  return PhColor(std::pow(c.r, 2.2f), std::pow(c.g, 2.2f), std::pow(c.b, 2.2f),
                 c.a);
}

bool matchesSize(const PhGpuTexture *texture, int width, int height) {
  return texture && texture->isValid() &&
         texture->width() == static_cast<uint32_t>(width) &&
         texture->height() == static_cast<uint32_t>(height);
}

} // namespace

struct PhRenderTextureResource::Impl {
  int width = 1920;
  int height = 1080;
  PhColor clearColor = PhColor::Transparent;
  std::unique_ptr<PhGpuTexture> sceneTarget;
  std::unique_ptr<PhGpuTexture> depthTarget;
  PhPostProcessChain postProcess;
};

PhRenderTextureResource::PhRenderTextureResource()
    : _impl(std::make_unique<Impl>()) {}

PhRenderTextureResource::~PhRenderTextureResource() = default;

void PhRenderTextureResource::setWidth(int width) {
  if (_impl->width == width)
    return;
  _impl->width = width;
  _impl->sceneTarget.reset();
  _impl->depthTarget.reset();
  markGpuDirty();
}

int PhRenderTextureResource::getWidth() const { return _impl->width; }

void PhRenderTextureResource::setHeight(int height) {
  if (_impl->height == height)
    return;
  _impl->height = height;
  _impl->sceneTarget.reset();
  _impl->depthTarget.reset();
  markGpuDirty();
}

int PhRenderTextureResource::getHeight() const { return _impl->height; }

void PhRenderTextureResource::setSize(int width, int height) {
  setWidth(width);
  setHeight(height);
}

void PhRenderTextureResource::setClearColor(const PhColor &color) {
  _impl->clearColor = color;
}

PhColor PhRenderTextureResource::getClearColor() const {
  return _impl->clearColor;
}

PhGpuTexture *PhRenderTextureResource::getColorTarget() const {
  return getGpuTexture();
}

PhGpuTexture *PhRenderTextureResource::getDepthTarget() const {
  if (!_impl->depthTarget)
    const_cast<PhRenderTextureResource *>(this)->prepareGpuResources();
  return _impl->depthTarget.get();
}

PhGpuTexture *PhRenderTextureResource::getSceneTarget() const {
  // Also rebuilt here for a new clear colour, which the target is created for:
  // this is the render thread, so the setter never has to touch the GPU.
  if (!_impl->sceneTarget ||
      _impl->sceneTarget->clearColor() != getSceneClearColor())
    const_cast<PhRenderTextureResource *>(this)->prepareGpuResources();
  return _impl->sceneTarget.get();
}

PhColor PhRenderTextureResource::getSceneClearColor() const {
  return toLinear(_impl->clearColor);
}

PhPostProcessChain &PhRenderTextureResource::postProcessChain() {
  return _impl->postProcess;
}

bool PhRenderTextureResource::postProcess(PhGpuCommandBuffer &cb) {
  PhGpuTexture *scene = getSceneTarget();
  PhGpuTexture *color = getColorTarget();
  if (!scene || !color)
    return false;
  _impl->postProcess.setSize(_impl->width, _impl->height);
  return _impl->postProcess.render(cb, *scene, *color);
}

bool PhRenderTextureResource::isSelfEnabled() const { return true; }

void PhRenderTextureResource::prepareGpuResources() {
  if (_impl->width <= 0 || _impl->height <= 0)
    return;

  if (!isGpuReady() && !createColorTarget(_impl->width, _impl->height,
                                          PhGpuTextureFormat::RGBA8))
    return;

  const PhColor sceneClear = getSceneClearColor();
  const bool sceneMatches =
      matchesSize(_impl->sceneTarget.get(), _impl->width, _impl->height) &&
      _impl->sceneTarget->clearColor() == sceneClear;
  const bool depthMatches =
      matchesSize(_impl->depthTarget.get(), _impl->width, _impl->height);
  if (sceneMatches && depthMatches)
    return;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;

  // The scene renders here in linear HDR; the post chain resolves it into the
  // sampled colour target. Single-sampled throughout, so the depth buffer can
  // be shared with the overlay pass that runs after tone mapping.
  if (!sceneMatches) {
    _impl->sceneTarget = gs->getDevice()->newTexture();
    _impl->sceneTarget->setType(PhGpuTextureType::Texture2D);
    _impl->sceneTarget->setFormat(PhPostProcessChain::HdrFormat);
    _impl->sceneTarget->setUsage(PhGpuTextureUsage::ColorTarget |
                                 PhGpuTextureUsage::Sampler);
    _impl->sceneTarget->setSize(_impl->width, _impl->height);
    _impl->sceneTarget->setMipLevels(1);
    _impl->sceneTarget->setClearColor(sceneClear);
    if (!_impl->sceneTarget->create())
      _impl->sceneTarget.reset();
  }

  if (!depthMatches) {
    _impl->depthTarget = gs->getDevice()->newTexture();
    _impl->depthTarget->setType(PhGpuTextureType::Texture2D);
    _impl->depthTarget->setFormat(PhGpuTextureFormat::D32F);
    _impl->depthTarget->setUsage(PhGpuTextureUsage::DepthStencilTarget);
    _impl->depthTarget->setSize(_impl->width, _impl->height);
    _impl->depthTarget->setMipLevels(1);
    if (!_impl->depthTarget->create())
      _impl->depthTarget.reset();
  }
}

std::shared_ptr<const PhImage> PhRenderTextureResource::acquireImage() const {
  PhGpuTexture *color = getColorTarget();
  if (!color || !color->isValid())
    return nullptr;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;

  auto image = std::make_shared<PhImage>(_impl->width, _impl->height,
                                         PhPixelFormat::RGBA8);

  // Serialize with scene rendering: a camera may be writing this target on a
  // runtime thread. download() submits its own command buffer and waits.
  std::lock_guard lock(PhGpuServer::renderMutex());
  auto commandBuffer = gs->getDevice()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid())
    return nullptr;
  if (!color->download(*commandBuffer, image->data()))
    return nullptr;
  return image;
}

void PhRenderTextureResource::onEnable() { prepareGpuResources(); }

// The base releases the colour target; the targets behind it go too, while the
// device that made them is still there to release them.
void PhRenderTextureResource::onDisable() {
  PhTextureResource::onDisable();
  _impl->sceneTarget.reset();
  _impl->depthTarget.reset();
  _impl->postProcess.invalidate();
}

PH_REGISTRATION {
  PhType<PhRenderTextureResource>("RenderTextureResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .property("width", &PhRenderTextureResource::getWidth,
                &PhRenderTextureResource::setWidth)
      .property("height", &PhRenderTextureResource::getHeight,
                &PhRenderTextureResource::setHeight)
      .property("clearColor", &PhRenderTextureResource::getClearColor,
                &PhRenderTextureResource::setClearColor);
}
