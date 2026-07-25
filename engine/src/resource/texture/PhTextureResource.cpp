#include "PhTextureResource.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include <mutex>

struct PhTextureResource::Impl {
  std::unique_ptr<PhGpuTexture> gpuTexture;
  std::unique_ptr<PhGpuSampler> gpuSampler;
  bool gpuReady = false;
  int gpuWidth = 0;
  int gpuHeight = 0;
  PhImage::Format imageFormat = PhImage::Format::Unknown;

  mutable std::mutex gpuMutex;

  PhTextureResource::FilterMode minFilter =
      PhTextureResource::FilterMode::Linear;
  PhTextureResource::FilterMode magFilter =
      PhTextureResource::FilterMode::Linear;
  PhTextureResource::WrapMode wrapU = PhTextureResource::WrapMode::Repeat;
  PhTextureResource::WrapMode wrapV = PhTextureResource::WrapMode::Repeat;
  PhTextureResource::WrapMode wrapW = PhTextureResource::WrapMode::Repeat;
};

PhTextureResource::PhTextureResource() : _impl(std::make_unique<Impl>()) {}

PhTextureResource::~PhTextureResource() { destroyGpuResources(); }

bool PhTextureResource::uploadImageToGpu(const PhImage &image) {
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

bool PhTextureResource::createSampler() {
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

bool PhTextureResource::createColorTarget(int width, int height,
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

PhGpuTexture *PhTextureResource::getGpuTexture() const {
  if (!_impl->gpuReady)
    const_cast<PhTextureResource *>(this)->prepareGpuResources();
  return _impl->gpuTexture.get();
}

PhGpuSampler *PhTextureResource::getGpuSampler() const {
  if (!_impl->gpuReady)
    const_cast<PhTextureResource *>(this)->prepareGpuResources();
  return _impl->gpuSampler.get();
}

bool PhTextureResource::isGpuReady() const { return _impl->gpuReady; }

void PhTextureResource::setMinFilter(FilterMode mode) {
  if (_impl->minFilter == mode)
    return;
  _impl->minFilter = mode;
  markGpuDirty();
  notifyPropertyChanged("minFilter");
}

void PhTextureResource::setMagFilter(FilterMode mode) {
  if (_impl->magFilter == mode)
    return;
  _impl->magFilter = mode;
  markGpuDirty();
  notifyPropertyChanged("magFilter");
}

void PhTextureResource::setWrapU(WrapMode mode) {
  if (_impl->wrapU == mode)
    return;
  _impl->wrapU = mode;
  markGpuDirty();
  notifyPropertyChanged("wrapU");
}

void PhTextureResource::setWrapV(WrapMode mode) {
  if (_impl->wrapV == mode)
    return;
  _impl->wrapV = mode;
  markGpuDirty();
  notifyPropertyChanged("wrapV");
}

void PhTextureResource::setWrapW(WrapMode mode) {
  if (_impl->wrapW == mode)
    return;
  _impl->wrapW = mode;
  markGpuDirty();
  notifyPropertyChanged("wrapW");
}

void PhTextureResource::update() {}

void PhTextureResource::onEnable() { prepareGpuResources(); }

void PhTextureResource::onDisable() { destroyGpuResources(); }

void PhTextureResource::markGpuDirty() {
  std::lock_guard lock(_impl->gpuMutex);
  _impl->gpuReady = false;
  markDirty();
}

void PhTextureResource::destroyGpuResources() {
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
  PhType<PhTextureResource>("PhTextureResource")
      .module("Phantom.Resource")
      .type_meta(PhMeta::Category, "Texture")
      .type_meta(PhMeta::AssetKind, "texture")
      .type_meta(PhMeta::AssetPreview, "texture")
      .type_meta(PhMeta::AssetIcon, "photo")
      .type_meta(PhMeta::AssetColor, "#ce9178")
      .base_class<PhResource>()
      .method("prepareGpuResources", &PhTextureResource::prepareGpuResources)
      .readonly_property("isGpuReady", &PhTextureResource::isGpuReady);
}
