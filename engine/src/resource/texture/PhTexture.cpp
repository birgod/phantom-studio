#include "PhTexture.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include <mutex>

struct PhTexture::Impl {
  std::unique_ptr<PhGpuTexture> gpuTexture;
  std::unique_ptr<PhGpuSampler> gpuSampler;
  bool gpuReady = false;
  int gpuWidth = 0;
  int gpuHeight = 0;
  PhImage::Format imageFormat = PhImage::Format::Unknown;

  mutable std::mutex gpuMutex;

  PhTexture::FilterMode minFilter = PhTexture::FilterMode::Linear;
  PhTexture::FilterMode magFilter = PhTexture::FilterMode::Linear;
  PhTexture::WrapMode wrapU = PhTexture::WrapMode::Repeat;
  PhTexture::WrapMode wrapV = PhTexture::WrapMode::Repeat;
  PhTexture::WrapMode wrapW = PhTexture::WrapMode::Repeat;
};

PhTexture::PhTexture() : _impl(std::make_unique<Impl>()) {}

PhTexture::~PhTexture() { destroyGpuResources(); }

bool PhTexture::uploadImageToGpu(const PhImage &image) {
  if (!image.isValid())
    return false;

  std::lock_guard lock(_impl->gpuMutex);

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  auto *device = gs->getDevice();

  PhGpuTextureFormat texFormat = PhGpuTextureFormat::RGBA8;
  switch (image.format()) {
  case PhImage::Format::R8:
    texFormat = PhGpuTextureFormat::R8;
    break;
  case PhImage::Format::RGB8:
    texFormat = PhGpuTextureFormat::RGBA8;
    break;
  case PhImage::Format::RGBA8:
    texFormat = PhGpuTextureFormat::RGBA8;
    break;
  default:
    return false;
  }

  const bool needsCreate =
      !_impl->gpuReady || !_impl->gpuTexture || !_impl->gpuSampler ||
      _impl->gpuWidth != image.width() || _impl->gpuHeight != image.height() ||
      _impl->imageFormat != image.format();

  if (needsCreate) {
    if (_impl->gpuTexture) {
      _impl->gpuTexture->destroy();
      _impl->gpuTexture.reset();
    }
    if (_impl->gpuSampler) {
      _impl->gpuSampler->destroy();
      _impl->gpuSampler.reset();
    }

    _impl->gpuTexture = device->newTexture();
    _impl->gpuTexture->setType(PhGpuTextureType::Texture2D);
    _impl->gpuTexture->setFormat(texFormat);
    _impl->gpuTexture->setSize(image.width(), image.height());
    _impl->gpuTexture->setUsage(PhGpuTextureUsage::Sampler);
    _impl->gpuTexture->setMipLevels(1);

    if (!_impl->gpuTexture->create())
      return false;

    if (!createSampler())
      return false;

    _impl->gpuWidth = image.width();
    _impl->gpuHeight = image.height();
    _impl->imageFormat = image.format();
  }

  auto cmdBuffer = device->acquireCommandBuffer();
  if (!cmdBuffer)
    return false;

  _impl->gpuTexture->uploadFromImage(*cmdBuffer, image);
  cmdBuffer->submit();

  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
  return true;
}

bool PhTexture::createSampler() {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  if (_impl->gpuSampler) {
    _impl->gpuSampler->destroy();
    _impl->gpuSampler.reset();
  }

  _impl->gpuSampler = gs->getDevice()->newSampler();

  auto mapFilter = [](FilterMode mode) {
    return mode == FilterMode::Linear ? PhGpuSamplerFilter::Linear
                                      : PhGpuSamplerFilter::Nearest;
  };

  auto mapWrap = [](WrapMode mode) {
    switch (mode) {
    case WrapMode::ClampToEdge:
      return PhGpuSamplerAddressMode::ClampToEdge;
    case WrapMode::MirroredRepeat:
      return PhGpuSamplerAddressMode::MirrorRepeat;
    case WrapMode::Repeat:
    default:
      return PhGpuSamplerAddressMode::Repeat;
    }
  };

  _impl->gpuSampler->setMinFilter(mapFilter(_impl->minFilter));
  _impl->gpuSampler->setMagFilter(mapFilter(_impl->magFilter));
  _impl->gpuSampler->setAddressModeU(mapWrap(_impl->wrapU));
  _impl->gpuSampler->setAddressModeV(mapWrap(_impl->wrapV));
  _impl->gpuSampler->setAddressModeW(mapWrap(_impl->wrapW));

  return _impl->gpuSampler->create();
}

bool PhTexture::createColorTarget(int width, int height,
                                  PhGpuTextureFormat format) {
  if (width <= 0 || height <= 0)
    return false;

  std::lock_guard lock(_impl->gpuMutex);

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  auto *device = gs->getDevice();

  if (_impl->gpuTexture) {
    _impl->gpuTexture->destroy();
    _impl->gpuTexture.reset();
  }

  _impl->gpuTexture = device->newTexture();
  _impl->gpuTexture->setType(PhGpuTextureType::Texture2D);
  _impl->gpuTexture->setFormat(format);
  _impl->gpuTexture->setSize(width, height);
  _impl->gpuTexture->setUsage(PhGpuTextureUsage::ColorTarget |
                              PhGpuTextureUsage::Sampler);
  _impl->gpuTexture->setMipLevels(1);

  if (!_impl->gpuTexture->create())
    return false;

  if (!createSampler())
    return false;

  _impl->gpuWidth = width;
  _impl->gpuHeight = height;
  _impl->imageFormat = PhImage::Format::Unknown;
  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
  return true;
}

PhGpuTexture *PhTexture::getGpuTexture() const {
  if (!_impl->gpuReady)
    const_cast<PhTexture *>(this)->prepareGpuResources();
  return _impl->gpuTexture.get();
}

PhGpuSampler *PhTexture::getGpuSampler() const {
  if (!_impl->gpuReady)
    const_cast<PhTexture *>(this)->prepareGpuResources();
  return _impl->gpuSampler.get();
}

bool PhTexture::isGpuReady() const { return _impl->gpuReady; }

void PhTexture::setMinFilter(FilterMode mode) {
  if (_impl->minFilter == mode)
    return;
  _impl->minFilter = mode;
  markGpuDirty();
  notifyPropertyChanged("minFilter");
}

void PhTexture::setMagFilter(FilterMode mode) {
  if (_impl->magFilter == mode)
    return;
  _impl->magFilter = mode;
  markGpuDirty();
  notifyPropertyChanged("magFilter");
}

void PhTexture::setWrapU(WrapMode mode) {
  if (_impl->wrapU == mode)
    return;
  _impl->wrapU = mode;
  markGpuDirty();
  notifyPropertyChanged("wrapU");
}

void PhTexture::setWrapV(WrapMode mode) {
  if (_impl->wrapV == mode)
    return;
  _impl->wrapV = mode;
  markGpuDirty();
  notifyPropertyChanged("wrapV");
}

void PhTexture::setWrapW(WrapMode mode) {
  if (_impl->wrapW == mode)
    return;
  _impl->wrapW = mode;
  markGpuDirty();
  notifyPropertyChanged("wrapW");
}

void PhTexture::update() {}

void PhTexture::onEnable() { prepareGpuResources(); }

void PhTexture::onDisable() { destroyGpuResources(); }

void PhTexture::markGpuDirty() {
  std::lock_guard lock(_impl->gpuMutex);
  _impl->gpuReady = false;
  markDirty();
}

void PhTexture::destroyGpuResources() {
  std::lock_guard lock(_impl->gpuMutex);
  if (_impl->gpuTexture) {
    _impl->gpuTexture->destroy();
    _impl->gpuTexture.reset();
  }
  if (_impl->gpuSampler) {
    _impl->gpuSampler->destroy();
    _impl->gpuSampler.reset();
  }
  _impl->gpuReady = false;
  _impl->gpuWidth = 0;
  _impl->gpuHeight = 0;
  _impl->imageFormat = PhImage::Format::Unknown;
}

PH_REGISTRATION {
  PhType<PhTexture>("PhTexture")
      .base_class<PhResource>()
      .method("prepareGpuResources", &PhTexture::prepareGpuResources)
      .readonly_property("isGpuReady", &PhTexture::isGpuReady);
}
