#include "PhTextureResource.hpp"
#include "PhBlockCompression.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhYCoCgResolver.hpp"
#include <mutex>

struct PhTextureResource::Impl {
  std::unique_ptr<PhGpuTexture> gpuTexture;
  std::unique_ptr<PhGpuSampler> gpuSampler;
  // Only for the YCoCg route: the compressed frame the resolve pass reads.
  // Null for every other texture, which is the common case.
  std::unique_ptr<PhGpuTexture> stagingTexture;
  std::unique_ptr<PhGpuSampler> stagingSampler;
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

namespace {

// The GPU format uncompressed CPU pixels are uploaded as. RGB8 widens to RGBA8
// during the copy; anything else without a match is rejected.
PhGpuTextureFormat gpuFormatFor(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::R8:
    return PhGpuTextureFormat::R8;
  case PhPixelFormat::RGB8:
  case PhPixelFormat::RGBA8:
    return PhGpuTextureFormat::RGBA8;
  default:
    return PhGpuTextureFormat::Unknown;
  }
}

// The GPU format a block-compressed image is sampled as. BC3_YCoCg is BC3
// bytes -- what differs is what the channels mean, which the resolve pass
// undoes rather than the sampler.
PhGpuTextureFormat blockGpuFormat(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::BC1_RGB:
    return PhGpuTextureFormat::BC1_RGBA;
  case PhPixelFormat::BC3_RGBA:
  case PhPixelFormat::BC3_YCoCg:
    return PhGpuTextureFormat::BC3_RGBA;
  default:
    return PhGpuTextureFormat::Unknown;
  }
}

} // namespace

bool PhTextureResource::uploadImageToGpu(const PhImage &image) {
  if (!image.isValid())
    return false;

  if (!phIsBlockCompressed(image.format()))
    return uploadDirect(image, gpuFormatFor(image.format()));

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  const PhGpuTextureFormat blockFormat = blockGpuFormat(image.format());
  if (blockFormat == PhGpuTextureFormat::Unknown ||
      !gs->getDevice()->supportsTextureFormat(blockFormat)) {
    // No BC on this device: spend the CPU rather than show nothing.
    PhImage decompressed;
    if (!phDecompressBlockImage(image, decompressed))
      return false;
    return uploadDirect(decompressed, PhGpuTextureFormat::RGBA8);
  }

  if (image.format() == PhPixelFormat::BC3_YCoCg)
    return uploadYCoCgResolved(image);

  return uploadDirect(image, blockFormat);
}

bool PhTextureResource::uploadDirect(const PhImage &image,
                                     PhGpuTextureFormat texFormat) {
  if (!image.isValid() || texFormat == PhGpuTextureFormat::Unknown)
    return false;

  std::lock_guard lock(_impl->gpuMutex);

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  auto *device = gs->getDevice();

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

bool PhTextureResource::uploadYCoCgResolved(const PhImage &image) {
  std::lock_guard lock(_impl->gpuMutex);

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  auto *device = gs->getDevice();

  const bool needsCreate = !_impl->gpuReady || !_impl->gpuTexture ||
                           !_impl->gpuSampler || !_impl->stagingTexture ||
                           _impl->gpuWidth != image.width() ||
                           _impl->gpuHeight != image.height() ||
                           _impl->imageFormat != image.format();

  if (needsCreate) {
    for (auto *texture : {&_impl->gpuTexture, &_impl->stagingTexture}) {
      if (*texture) {
        (*texture)->destroy();
        texture->reset();
      }
    }
    for (auto *sampler : {&_impl->gpuSampler, &_impl->stagingSampler}) {
      if (*sampler) {
        (*sampler)->destroy();
        sampler->reset();
      }
    }

    // The blocks land here untouched, and the resolve pass reads them.
    _impl->stagingTexture = device->newTexture();
    _impl->stagingTexture->setType(PhGpuTextureType::Texture2D);
    _impl->stagingTexture->setFormat(PhGpuTextureFormat::BC3_RGBA);
    _impl->stagingTexture->setSize(image.width(), image.height());
    _impl->stagingTexture->setUsage(PhGpuTextureUsage::Sampler);
    _impl->stagingTexture->setMipLevels(1);
    if (!_impl->stagingTexture->create())
      return false;

    // Point sampling: the pass is one texel to one pixel, and filtering the
    // chroma before its per-block scale is undone would mix incomparable
    // numbers.
    _impl->stagingSampler = device->newSampler();
    _impl->stagingSampler->setMinFilter(PhGpuSamplerFilter::Nearest);
    _impl->stagingSampler->setMagFilter(PhGpuSamplerFilter::Nearest);
    _impl->stagingSampler->setAddressModeU(
        PhGpuSamplerAddressMode::ClampToEdge);
    _impl->stagingSampler->setAddressModeV(
        PhGpuSamplerAddressMode::ClampToEdge);
    _impl->stagingSampler->setAddressModeW(
        PhGpuSamplerAddressMode::ClampToEdge);
    if (!_impl->stagingSampler->create())
      return false;

    // What the rest of the engine sees: an ordinary RGBA8 texture.
    _impl->gpuTexture = device->newTexture();
    _impl->gpuTexture->setType(PhGpuTextureType::Texture2D);
    _impl->gpuTexture->setFormat(PhGpuTextureFormat::RGBA8);
    _impl->gpuTexture->setSize(image.width(), image.height());
    _impl->gpuTexture->setUsage(PhGpuTextureUsage::Sampler |
                                PhGpuTextureUsage::ColorTarget);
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

  if (!_impl->stagingTexture->uploadFromImage(*cmdBuffer, image, true))
    return false;
  if (!PhYCoCgResolver::resolve(*cmdBuffer, *_impl->stagingTexture,
                                *_impl->stagingSampler, *_impl->gpuTexture))
    return false;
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
  if (_impl->stagingTexture) {
    _impl->stagingTexture->destroy();
    _impl->stagingTexture.reset();
  }
  if (_impl->stagingSampler) {
    _impl->stagingSampler->destroy();
    _impl->stagingSampler.reset();
  }
  _impl->gpuReady = false;
  _impl->gpuWidth = 0;
  _impl->gpuHeight = 0;
  _impl->imageFormat = PhImage::Format::Unknown;
}

PH_REGISTRATION {
  PhType<PhTextureResource>("TextureResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Texture")
      .type_meta(PhMeta::AssetKind, "texture")
      .type_meta(PhMeta::AssetPreview, "texture")
      .type_meta(PhMeta::AssetIcon, "photo")
      .type_meta(PhMeta::AssetColor, "#ce9178")
      .base_class<PhResource>()
      .method("prepareGpuResources", &PhTextureResource::prepareGpuResources)
      .readonly_property("isGpuReady", &PhTextureResource::isGpuReady);
}
