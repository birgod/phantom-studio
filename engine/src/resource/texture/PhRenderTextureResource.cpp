#include "PhRenderTextureResource.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhPostProcessChain.hpp"
#include "PhReflection.hpp"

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
  if (!_impl->sceneTarget)
    const_cast<PhRenderTextureResource *>(this)->prepareGpuResources();
  return _impl->sceneTarget.get();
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

  const bool depthMatches =
      _impl->depthTarget && _impl->depthTarget->isValid() &&
      _impl->depthTarget->width() == static_cast<uint32_t>(_impl->width) &&
      _impl->depthTarget->height() == static_cast<uint32_t>(_impl->height);
  if (depthMatches)
    return;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;

  // The scene renders here in linear HDR; the post chain resolves it into the
  // sampled colour target. Single-sampled throughout, so the depth buffer can
  // be shared with the overlay pass that runs after tone mapping.
  _impl->sceneTarget = gs->getDevice()->newTexture();
  _impl->sceneTarget->setType(PhGpuTextureType::Texture2D);
  _impl->sceneTarget->setFormat(PhPostProcessChain::HdrFormat);
  _impl->sceneTarget->setUsage(PhGpuTextureUsage::ColorTarget |
                               PhGpuTextureUsage::Sampler);
  _impl->sceneTarget->setSize(_impl->width, _impl->height);
  _impl->sceneTarget->setMipLevels(1);
  if (!_impl->sceneTarget->create())
    _impl->sceneTarget.reset();

  _impl->depthTarget = gs->getDevice()->newTexture();
  _impl->depthTarget->setType(PhGpuTextureType::Texture2D);
  _impl->depthTarget->setFormat(PhGpuTextureFormat::D32F);
  _impl->depthTarget->setUsage(PhGpuTextureUsage::DepthStencilTarget);
  _impl->depthTarget->setSize(_impl->width, _impl->height);
  _impl->depthTarget->setMipLevels(1);
  if (!_impl->depthTarget->create())
    _impl->depthTarget.reset();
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
