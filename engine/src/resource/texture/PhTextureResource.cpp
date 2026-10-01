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
#include "PhYuvResolver.hpp"
#include <mutex>

struct PhTextureResource::Impl {
  std::unique_ptr<PhGpuTexture> gpuTexture;
  // Set when the pixels are drawn by someone else (a canvas master frame).
  // Takes precedence over gpuTexture, which stays null in that case.
  std::shared_ptr<PhGpuTexture> adoptedTexture;
  std::unique_ptr<PhGpuSampler> gpuSampler;
  // Only for the resolve routes: the planes the resolve pass reads. For YCoCg,
  // [0] is the BC3 YCoCg plane and [1] the BC4 alpha of Hap Q Alpha (null when
  // the frame has none); for YUV, [0] is luma and [1] the half-size chroma.
  // Null for every other texture, which is the common case.
  std::unique_ptr<PhGpuTexture> stagingTexture[2];
  std::unique_ptr<PhGpuSampler> stagingSampler;
  // YUV only: chroma is half size, so it is filtered up rather than pointed.
  std::unique_ptr<PhGpuSampler> chromaSampler;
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
  case PhPixelFormat::BGRA8:
    // Sampled as BGRA rather than swapped on the CPU: a capture card hands its
    // frames over in this order, and the GPU reads it natively.
    return PhGpuTextureFormat::BGRA8;
  default:
    return PhGpuTextureFormat::Unknown;
  }
}

// The GPU format a single block plane is sampled as. BC3_YCoCg is BC3 bytes --
// what differs is what the channels mean, which the resolve pass undoes rather
// than the sampler.
PhGpuTextureFormat blockGpuFormat(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::BC1_RGB:
    return PhGpuTextureFormat::BC1_RGBA;
  case PhPixelFormat::BC3_RGBA:
  case PhPixelFormat::BC3_YCoCg:
    return PhGpuTextureFormat::BC3_RGBA;
  case PhPixelFormat::BC4_R:
    return PhGpuTextureFormat::BC4_R;
  default:
    return PhGpuTextureFormat::Unknown;
  }
}

// Whether the channels have to be turned back into colour before anything else
// can read them. Both Hap Q shapes do; plain BC1/BC3 are already RGB(A).
bool needsYCoCgResolve(PhPixelFormat format) {
  return format == PhPixelFormat::BC3_YCoCg ||
         format == PhPixelFormat::BC3_YCoCg_BC4_A;
}

// Every plane has to be sampleable, or the whole frame takes the CPU path --
// there is no useful half of a Hap Q Alpha frame.
bool deviceSamplesEveryPlane(const PhGpuDevice &device, PhPixelFormat format) {
  for (int plane = 0; plane < phImagePlaneCount(format); ++plane) {
    const PhGpuTextureFormat gpuFormat =
        blockGpuFormat(phImagePlaneFormat(format, plane));
    if (gpuFormat == PhGpuTextureFormat::Unknown ||
        !device.supportsTextureFormat(gpuFormat))
      return false;
  }
  return true;
}

} // namespace

bool PhTextureResource::uploadImageToGpu(const PhImage &image) {
  if (!image.isValid())
    return false;

  if (phIsYuvFormat(image.format()))
    return uploadYuvResolved(image);

  if (!phIsBlockCompressed(image.format()))
    return uploadDirect(image, gpuFormatFor(image.format()));

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  if (!deviceSamplesEveryPlane(*gs->getDevice(), image.format())) {
    // No BC on this device: spend the CPU rather than show nothing.
    PhImage decompressed;
    if (!phDecompressBlockImage(image, decompressed))
      return false;
    return uploadDirect(decompressed, PhGpuTextureFormat::RGBA8);
  }

  if (needsYCoCgResolve(image.format()))
    return uploadYCoCgResolved(image);

  return uploadDirect(image, blockGpuFormat(image.format()));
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
  // Not waiting for idle: the pixels are already in the transfer buffer, and
  // anything that samples the texture is submitted after this on the same
  // queue. Waiting made every streamed frame (a movie, a camera) wait for the
  // whole GPU -- on Direct3D 12 including queued presents, so up to a display
  // refresh -- inside the render lock: ~22ms per 1080p frame, which pushed the
  // scene below its rate and stalled every other runtime waiting on the lock.
  cmdBuffer->submit(/*waitForIdle=*/false);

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

  const int planeCount = phImagePlaneCount(image.format());

  const bool needsCreate = !_impl->gpuReady || !_impl->gpuTexture ||
                           !_impl->gpuSampler || !_impl->stagingTexture[0] ||
                           _impl->gpuWidth != image.width() ||
                           _impl->gpuHeight != image.height() ||
                           _impl->imageFormat != image.format();

  if (needsCreate) {
    for (auto *texture : {&_impl->gpuTexture, &_impl->stagingTexture[0],
                          &_impl->stagingTexture[1]}) {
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

    // The blocks land here untouched, and the resolve pass reads them. One
    // texture per plane, because a plane is what a texture can hold.
    for (int plane = 0; plane < planeCount; ++plane) {
      auto &staging = _impl->stagingTexture[plane];
      staging = device->newTexture();
      staging->setType(PhGpuTextureType::Texture2D);
      staging->setFormat(plane == 0 ? PhGpuTextureFormat::BC3_RGBA
                                    : PhGpuTextureFormat::BC4_R);
      staging->setSize(image.width(), image.height());
      staging->setUsage(PhGpuTextureUsage::Sampler);
      staging->setMipLevels(1);
      if (!staging->create())
        return false;
    }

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

  for (int plane = 0; plane < planeCount; ++plane)
    if (!_impl->stagingTexture[plane]->uploadFromImage(*cmdBuffer, image, true,
                                                       plane))
      return false;
  if (!PhYCoCgResolver::resolve(*cmdBuffer, *_impl->stagingTexture[0],
                                *_impl->stagingSampler, *_impl->gpuTexture,
                                _impl->stagingTexture[1].get(),
                                _impl->stagingSampler.get()))
    return false;
  // Not waiting for idle, for the same reason as uploadDirect.
  cmdBuffer->submit(/*waitForIdle=*/false);

  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
  return true;
}

bool PhTextureResource::uploadYuvResolved(const PhImage &image) {
  std::lock_guard lock(_impl->gpuMutex);

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;

  auto *device = gs->getDevice();

  const bool needsCreate =
      !_impl->gpuReady || !_impl->gpuTexture || !_impl->gpuSampler ||
      !_impl->stagingTexture[0] || !_impl->stagingTexture[1] ||
      !_impl->stagingSampler || !_impl->chromaSampler ||
      _impl->gpuWidth != image.width() || _impl->gpuHeight != image.height() ||
      _impl->imageFormat != image.format();

  if (needsCreate) {
    for (auto *texture : {&_impl->gpuTexture, &_impl->stagingTexture[0],
                          &_impl->stagingTexture[1]}) {
      if (*texture) {
        (*texture)->destroy();
        texture->reset();
      }
    }
    for (auto *sampler : {&_impl->gpuSampler, &_impl->stagingSampler,
                          &_impl->chromaSampler}) {
      if (*sampler) {
        (*sampler)->destroy();
        sampler->reset();
      }
    }

    // One texture per plane, each at the plane's own size: luma R8 at full
    // size, the interleaved chroma pair RG8 at half.
    for (int plane = 0; plane < 2; ++plane) {
      auto &staging = _impl->stagingTexture[plane];
      staging = device->newTexture();
      staging->setType(PhGpuTextureType::Texture2D);
      staging->setFormat(plane == 0 ? PhGpuTextureFormat::R8
                                    : PhGpuTextureFormat::RG8);
      staging->setSize(phImagePlaneWidth(image.width(), image.format(), plane),
                       phImagePlaneHeight(image.height(), image.format(),
                                          plane));
      staging->setUsage(PhGpuTextureUsage::Sampler);
      staging->setMipLevels(1);
      if (!staging->create())
        return false;
    }

    // Luma maps one texel to one pixel; chroma is upsampled, so filtered.
    auto makeSampler = [&](PhGpuSamplerFilter filter) {
      auto sampler = device->newSampler();
      sampler->setMinFilter(filter);
      sampler->setMagFilter(filter);
      sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
      sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
      sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
      return sampler->create() ? std::move(sampler) : nullptr;
    };
    _impl->stagingSampler = makeSampler(PhGpuSamplerFilter::Nearest);
    _impl->chromaSampler = makeSampler(PhGpuSamplerFilter::Linear);
    if (!_impl->stagingSampler || !_impl->chromaSampler)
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

  for (int plane = 0; plane < 2; ++plane)
    if (!_impl->stagingTexture[plane]->uploadFromImage(*cmdBuffer, image, true,
                                                       plane))
      return false;
  if (!PhYuvResolver::resolve(*cmdBuffer, *_impl->stagingTexture[0],
                              *_impl->stagingSampler, *_impl->stagingTexture[1],
                              *_impl->chromaSampler, image.yuvEncoding(),
                              *_impl->gpuTexture))
    return false;
  // Not waiting for idle, for the same reason as uploadDirect.
  cmdBuffer->submit(/*waitForIdle=*/false);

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

bool PhTextureResource::adoptGpuTexture(std::shared_ptr<PhGpuTexture> texture) {
  std::lock_guard lock(_impl->gpuMutex);

  if (_impl->adoptedTexture == texture)
    return texture != nullptr;

  // Whatever we drew ourselves is no longer what this resource shows.
  if (_impl->gpuTexture) {
    _impl->gpuTexture->destroy();
    _impl->gpuTexture.reset();
  }

  _impl->adoptedTexture = std::move(texture);
  if (!_impl->adoptedTexture) {
    _impl->gpuReady = false;
    _impl->gpuWidth = 0;
    _impl->gpuHeight = 0;
    return false;
  }

  if (!_impl->gpuSampler && !createSampler())
    return false;

  _impl->gpuWidth = static_cast<int>(_impl->adoptedTexture->width());
  _impl->gpuHeight = static_cast<int>(_impl->adoptedTexture->height());
  _impl->imageFormat = PhImage::Format::Unknown;
  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
  return true;
}

PhGpuTexture *PhTextureResource::getGpuTexture() const {
  if (!_impl->gpuReady)
    const_cast<PhTextureResource *>(this)->prepareGpuResources();
  return _impl->adoptedTexture ? _impl->adoptedTexture.get()
                               : _impl->gpuTexture.get();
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
  // Only ever release an adopted texture -- its owner destroys it.
  _impl->adoptedTexture.reset();
  if (_impl->gpuSampler) {
    _impl->gpuSampler->destroy();
    _impl->gpuSampler.reset();
  }
  for (auto &staging : _impl->stagingTexture) {
    if (staging) {
      staging->destroy();
      staging.reset();
    }
  }
  if (_impl->stagingSampler) {
    _impl->stagingSampler->destroy();
    _impl->stagingSampler.reset();
  }
  if (_impl->chromaSampler) {
    _impl->chromaSampler->destroy();
    _impl->chromaSampler.reset();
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
