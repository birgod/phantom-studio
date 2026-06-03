#include "PhRenderTexture.hpp"
#include "PhEngine.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuTexture.hpp"
#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"

struct PhRenderTexture::Impl {
  int width = 1920;
  int height = 1080;
  PhColor clearColor{0.0f, 0.0f, 0.0f, 1.0f};
  std::unique_ptr<PhGpuTexture> depthTarget;
};

PhRenderTexture::PhRenderTexture() : _impl(std::make_unique<Impl>()) {}

PhRenderTexture::~PhRenderTexture() = default;

void PhRenderTexture::setWidth(int width) {
  if (_impl->width == width)
    return;
  _impl->width = width;
  _impl->depthTarget.reset();
  markGpuDirty();
}

int PhRenderTexture::getWidth() const { return _impl->width; }

void PhRenderTexture::setHeight(int height) {
  if (_impl->height == height)
    return;
  _impl->height = height;
  _impl->depthTarget.reset();
  markGpuDirty();
}

int PhRenderTexture::getHeight() const { return _impl->height; }

void PhRenderTexture::setSize(int width, int height) {
  setWidth(width);
  setHeight(height);
}

void PhRenderTexture::setClearColor(const PhColor &color) {
  _impl->clearColor = color;
}

PhColor PhRenderTexture::getClearColor() const { return _impl->clearColor; }

PhGpuTexture *PhRenderTexture::getColorTarget() const { return getGpuTexture(); }

PhGpuTexture *PhRenderTexture::getDepthTarget() const {
  if (!_impl->depthTarget)
    const_cast<PhRenderTexture *>(this)->prepareGpuResources();
  return _impl->depthTarget.get();
}

bool PhRenderTexture::shouldAutoEnable() const { return true; }

void PhRenderTexture::prepareGpuResources() {
  if (_impl->width <= 0 || _impl->height <= 0)
    return;

  if (!isGpuReady() &&
      !createColorTarget(_impl->width, _impl->height, PhGpuTextureFormat::RGBA8))
    return;

  const bool depthMatches =
      _impl->depthTarget && _impl->depthTarget->isValid() &&
      _impl->depthTarget->width() == static_cast<uint32_t>(_impl->width) &&
      _impl->depthTarget->height() == static_cast<uint32_t>(_impl->height);
  if (depthMatches)
    return;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice())
    return;

  _impl->depthTarget = gs->getDevice()->newTexture();
  _impl->depthTarget->setType(PhGpuTextureType::Texture2D);
  _impl->depthTarget->setFormat(PhGpuTextureFormat::D32F);
  _impl->depthTarget->setUsage(PhGpuTextureUsage::DepthStencilTarget);
  _impl->depthTarget->setSize(_impl->width, _impl->height);
  _impl->depthTarget->setMipLevels(1);
  if (!_impl->depthTarget->create())
    _impl->depthTarget.reset();
}

void PhRenderTexture::onEnable() { prepareGpuResources(); }

PH_REGISTRATION {
  PhType<PhRenderTexture>("PhRenderTexture")
      .constructor<>()
      .base_class<PhTexture>()
      .property("width", &PhRenderTexture::getWidth, &PhRenderTexture::setWidth)
      .property("height", &PhRenderTexture::getHeight,
                &PhRenderTexture::setHeight)
      .property("clearColor", &PhRenderTexture::getClearColor,
                &PhRenderTexture::setClearColor);
}
