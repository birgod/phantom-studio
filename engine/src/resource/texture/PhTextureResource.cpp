#include "resource/texture/PhTextureResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhBlockCompression.hpp"
#include "core/PhImage.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhHalf.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhYCoCgResolver.hpp"
#include "render/PhYuvResolver.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <mutex>
#include <optional>
#include <unordered_map>

struct PhTextureResource::Impl {
  std::unique_ptr<PhGpuTexture> gpuTexture;
  // Set when the pixels are drawn by someone else (a canvas master frame).
  // Takes precedence over gpuTexture, which stays null in that case.
  std::shared_ptr<PhGpuTexture> adoptedTexture;
  // One sampler per filter/wrap setting this texture has had, kept until the
  // GPU resources go. A renderer may hold the one it fetched for the rest of
  // its frame (a projector collects it up front), so a setting changed in the
  // meantime must not destroy it -- the next fetch just picks another. The
  // settings are few, and a texture only ever goes through a handful of them.
  std::unordered_map<uint32_t, std::unique_ptr<PhGpuSampler>> samplers;
  // Only for the resolve routes: the planes the resolve pass reads. For YCoCg,
  // [0] is the BC3 YCoCg plane and [1] the BC4 alpha of Hap Q Alpha (null when
  // the frame has none); for YUV, [0] is luma and [1] the half-size chroma.
  // Null for every other texture, which is the common case.
  std::unique_ptr<PhGpuTexture> stagingTexture[2];
  std::unique_ptr<PhGpuSampler> stagingSampler;
  // YUV only: chroma is half size, so it is filtered up rather than pointed.
  std::unique_ptr<PhGpuSampler> chromaSampler;
  // The light curve of the last picture that had one, on the GPU.
  std::shared_ptr<const PhLightCurve> curve;
  std::unique_ptr<PhGpuTexture> curveTexture;
  std::unique_ptr<PhGpuSampler> curveSampler;
  bool gpuReady = false;
  int gpuWidth = 0;
  int gpuHeight = 0;
  PhImage::Format imageFormat = PhImage::Format::Unknown;

  std::atomic<bool> mipmapped{false};

  mutable std::mutex gpuMutex;

  PhTextureFilter minFilter = PhTextureFilter::Linear;
  PhTextureFilter magFilter = PhTextureFilter::Linear;
  PhTextureWrap wrapU = PhTextureWrap::Repeat;
  PhTextureWrap wrapV = PhTextureWrap::Repeat;
  bool anisotropic = false;

  // `wanted` in curveTexture, uploaded with `commands` unless it is there.
  bool prepareCurve(PhGpuDevice &device, PhGpuCommandBuffer &commands,
                    const std::shared_ptr<const PhLightCurve> &wanted);
};

bool PhTextureResource::Impl::prepareCurve(
    PhGpuDevice &device, PhGpuCommandBuffer &commands,
    const std::shared_ptr<const PhLightCurve> &wanted) {
  if (curve == wanted && curveTexture && curveSampler)
    return true;
  curve.reset();
  if (curveTexture) {
    curveTexture->destroy();
    curveTexture.reset();
  }
  if (!curveSampler) {
    auto sampler = device.newSampler();
    sampler->setMinFilter(PhGpuSamplerFilter::Linear);
    sampler->setMagFilter(PhGpuSamplerFilter::Linear);
    sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!sampler->create())
      return false;
    curveSampler = std::move(sampler);
  }

  const int count = static_cast<int>(wanted->entries.size());
  PhImage row(count, 1, PhPixelFormat::RGBA16F);
  if (!row.isValid())
    return false;
  auto *halves = reinterpret_cast<uint16_t *>(row.data());
  for (const PhRgbF &entry : wanted->entries)
    for (const float value : {entry.r, entry.g, entry.b, 1.0f})
      *halves++ = phFloatToHalf(value);

  auto texture = device.newTexture();
  texture->setType(PhGpuTextureType::Texture2D);
  texture->setFormat(PhGpuTextureFormat::RGBA16F);
  texture->setSize(count, 1);
  texture->setUsage(PhGpuTextureUsage::Sampler);
  texture->setMipLevels(1);
  if (!texture->create() || !texture->uploadFromImage(commands, row))
    return false;
  curveTexture = std::move(texture);
  curve = wanted;
  return true;
}

PhTextureResource::PhTextureResource(PhTextureWrap wrap)
    : _impl(std::make_unique<Impl>()) {
  _impl->wrapU = wrap;
  _impl->wrapV = wrap;
}

PhTextureResource::~PhTextureResource() { destroyGpuResources(); }

namespace {

// The GPU format uncompressed CPU pixels are uploaded as. RGB8 widens to RGBA8
// during the copy, and so does R8: a texture of one channel is red to whoever
// samples it, not grey. Anything else without a match is rejected.
PhGpuTextureFormat gpuFormatFor(PhPixelFormat format) {
  switch (format) {
  case PhPixelFormat::R8:
  case PhPixelFormat::RGB8:
  case PhPixelFormat::RGBA8:
    return PhGpuTextureFormat::RGBA8;
  case PhPixelFormat::BGRA8:
    // Sampled as BGRA rather than swapped on the CPU: a capture card hands its
    // frames over in this order, and the GPU reads it natively.
    return PhGpuTextureFormat::BGRA8;
  case PhPixelFormat::RGBA16F:
    // Data (a colour lookup table) or linear light (an HDR picture), uploaded
    // verbatim: what draws a float texture takes it for light
    // (phHoldsLinearLight).
    return PhGpuTextureFormat::RGBA16F;
  default:
    return PhGpuTextureFormat::Unknown;
  }
}

// The GPU format a YUV image's plane is uploaded to, before the resolve.
PhGpuTextureFormat yuvPlaneGpuFormat(PhPixelFormat format, int plane) {
  if (format == PhPixelFormat::V210) // the words' halves, read back exactly
    return PhGpuTextureFormat::RGBA16;
  switch (phImagePlaneFormat(format, plane)) {
  case PhPixelFormat::R8:
    return PhGpuTextureFormat::R8;
  case PhPixelFormat::RG8:
    return PhGpuTextureFormat::RG8;
  case PhPixelFormat::R16:
    return PhGpuTextureFormat::R16;
  case PhPixelFormat::RG16:
    return PhGpuTextureFormat::RG16;
  default:
    return PhGpuTextureFormat::RGBA8; // UYVY's pairs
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
  case PhPixelFormat::BC5_RG:
    return PhGpuTextureFormat::BC5_RG;
  case PhPixelFormat::BC6H_RGB:
    return PhGpuTextureFormat::BC6H_RGB;
  case PhPixelFormat::BC7_RGBA:
    return PhGpuTextureFormat::BC7_RGBA;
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

// The smaller copies are drawn, one from the other. Blocks cannot be drawn
// into: theirs come with the picture.
PhGpuTextureUsage usageWith(uint32_t mipLevels, PhPixelFormat format) {
  return mipLevels > 1 && !phIsBlockCompressed(format)
             ? PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget
             : PhGpuTextureUsage::Sampler;
}

} // namespace

bool PhTextureResource::setMipmapped(bool mipmapped) {
  return _impl->mipmapped.exchange(mipmapped) != mipmapped;
}

bool PhTextureResource::isMipmapped() const { return _impl->mipmapped; }

uint32_t PhTextureResource::pictureLevels(const PhImage &image) const {
  if (!image.mipmaps().empty())
    return static_cast<uint32_t>(image.mipmaps().size() + 1);
  if (!_impl->mipmapped || phIsBlockCompressed(image.format()))
    return 1;
  return static_cast<uint32_t>(std::bit_width(
      static_cast<uint32_t>(std::max(image.width(), image.height()))));
}

bool PhTextureResource::uploadImageToGpu(const PhImage &image) {
  if (!image.isValid())
    return false;

  if (phIsYuvFormat(image.format()))
    return uploadYuvResolved(image);

  if (image.lightCurve())
    return uploadRgbResolved(image);

  if (!phIsBlockCompressed(image.format()))
    return uploadDirect(image, gpuFormatFor(image.format()));

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;

  if (!deviceSamplesEveryPlane(*gs->device(), image.format())) {
    // No BC on this device: spend the CPU rather than show nothing.
    PhImage decompressed;
    if (!phDecompressBlockImage(image, decompressed))
      return false;
    return uploadDirect(decompressed, gpuFormatFor(decompressed.format()));
  }

  if (needsYCoCgResolve(image.format()))
    return uploadYCoCgResolved(image);

  return uploadDirect(image, blockGpuFormat(image.format()));
}

std::unique_ptr<PhGpuTexture>
PhTextureResource::buildGpuTexture(const PhImage &image) const {
  if (!image.isValid() || phIsYuvFormat(image.format()) || image.lightCurve())
    return nullptr;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = gs ? gs->device() : nullptr;
  if (!device)
    return nullptr;

  PhImage decompressed;
  const PhImage *pixels = &image;
  PhGpuTextureFormat format = gpuFormatFor(image.format());
  if (phIsBlockCompressed(image.format())) {
    if (deviceSamplesEveryPlane(*device, image.format())) {
      if (needsYCoCgResolve(image.format()))
        return nullptr;
      format = blockGpuFormat(image.format());
    } else {
      if (!phDecompressBlockImage(image, decompressed))
        return nullptr;
      pixels = &decompressed;
      format = gpuFormatFor(decompressed.format());
    }
  }
  if (format == PhGpuTextureFormat::Unknown)
    return nullptr;

  const uint32_t mipLevels = pictureLevels(*pixels);
  auto texture = device->newTexture();
  texture->setType(PhGpuTextureType::Texture2D);
  texture->setFormat(format);
  texture->setSize(pixels->width(), pixels->height());
  texture->setUsage(usageWith(mipLevels, pixels->format()));
  texture->setMipLevels(mipLevels);
  if (!texture->create())
    return nullptr;
  auto commands = device->acquireCommandBuffer();
  if (!commands)
    return nullptr;
  texture->uploadFromImage(*commands, *pixels);
  if (pixels->mipmaps().empty())
    commands->generateMipmaps(*texture);
  // Submitted before it is published, so every draw that can see it is
  // submitted after the copy.
  commands->submit(/*waitForIdle=*/false);
  return texture;
}

void PhTextureResource::publishGpuTexture(std::unique_ptr<PhGpuTexture> texture,
                                          const PhImage &image) {
  if (!texture)
    return;
  std::unique_ptr<PhGpuTexture> before;
  {
    const std::lock_guard render(PhGpuServer::renderMutex());
    const std::lock_guard lock(_impl->gpuMutex);
    before = std::move(_impl->gpuTexture);
    _impl->gpuTexture = std::move(texture);
    _impl->gpuWidth = image.width();
    _impl->gpuHeight = image.height();
    _impl->imageFormat = image.format();
    currentSampler();
    _impl->gpuReady = true;
    if (before)
      before->destroy();
  }
  clearDirty();
  incrementVersion();
}

bool PhTextureResource::uploadDirect(const PhImage &image,
                                     PhGpuTextureFormat texFormat) {
  if (!image.isValid() || texFormat == PhGpuTextureFormat::Unknown)
    return false;

  std::lock_guard lock(_impl->gpuMutex);

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;

  auto *device = gs->device();
  const uint32_t mipLevels = pictureLevels(image);

  const bool needsCreate = !_impl->gpuReady || !_impl->gpuTexture ||
                           _impl->gpuWidth != image.width() ||
                           _impl->gpuHeight != image.height() ||
                           _impl->imageFormat != image.format() ||
                           _impl->gpuTexture->format() != texFormat ||
                           _impl->gpuTexture->mipLevels() != mipLevels;

  if (needsCreate) {
    if (_impl->gpuTexture) {
      _impl->gpuTexture->destroy();
      _impl->gpuTexture.reset();
    }

    _impl->gpuTexture = device->newTexture();
    _impl->gpuTexture->setType(PhGpuTextureType::Texture2D);
    _impl->gpuTexture->setFormat(texFormat);
    _impl->gpuTexture->setSize(image.width(), image.height());
    _impl->gpuTexture->setUsage(usageWith(mipLevels, image.format()));
    _impl->gpuTexture->setMipLevels(mipLevels);

    if (!_impl->gpuTexture->create())
      return false;

    if (!currentSampler())
      return false;

    _impl->gpuWidth = image.width();
    _impl->gpuHeight = image.height();
    _impl->imageFormat = image.format();
  }

  auto cmdBuffer = device->acquireCommandBuffer();
  if (!cmdBuffer)
    return false;

  _impl->gpuTexture->uploadFromImage(*cmdBuffer, image);
  if (image.mipmaps().empty())
    cmdBuffer->generateMipmaps(*_impl->gpuTexture);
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

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;

  auto *device = gs->device();

  const int planeCount = phImagePlaneCount(image.format());

  const bool needsCreate =
      !_impl->gpuReady || !_impl->gpuTexture || !_impl->stagingTexture[0] ||
      _impl->gpuWidth != image.width() || _impl->gpuHeight != image.height() ||
      _impl->imageFormat != image.format() ||
      _impl->gpuTexture->format() != PhGpuTextureFormat::RGBA8;

  if (needsCreate) {
    for (auto *texture : {&_impl->gpuTexture, &_impl->stagingTexture[0],
                          &_impl->stagingTexture[1]}) {
      if (*texture) {
        (*texture)->destroy();
        texture->reset();
      }
    }
    if (_impl->stagingSampler) {
      _impl->stagingSampler->destroy();
      _impl->stagingSampler.reset();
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

    if (!currentSampler())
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

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;

  auto *device = gs->device();

  // NV12 is two planes, UYVY one (its pairs as RGBA8 texels).
  const int planes = phImagePlaneCount(image.format());
  // An SDR BT.709 picture is resolved as it always was, into RGBA8. Anything
  // else -- HDR, wider primaries, a camera's log -- into linear light
  // (RGBA16F): the engine keeps its highlights and colours, and whatever draws
  // it converts it for its own target (phHoldsLinearLight).
  const PhGpuTextureFormat resolvedFormat =
      image.colorSpace() == PhColorSpace{} && !image.lightCurve()
          ? PhGpuTextureFormat::RGBA8
          : PhGpuTextureFormat::RGBA16F;
  const bool needsCreate =
      !_impl->gpuReady || !_impl->gpuTexture || !_impl->stagingTexture[0] ||
      (planes > 1 && !_impl->stagingTexture[1]) || !_impl->stagingSampler ||
      !_impl->chromaSampler || _impl->gpuWidth != image.width() ||
      _impl->gpuHeight != image.height() ||
      _impl->imageFormat != image.format() ||
      _impl->gpuTexture->format() != resolvedFormat;

  if (needsCreate) {
    for (auto *texture : {&_impl->gpuTexture, &_impl->stagingTexture[0],
                          &_impl->stagingTexture[1]}) {
      if (*texture) {
        (*texture)->destroy();
        texture->reset();
      }
    }
    for (auto *sampler : {&_impl->stagingSampler, &_impl->chromaSampler}) {
      if (*sampler) {
        (*sampler)->destroy();
        sampler->reset();
      }
    }

    // One texture per plane, each at the plane's own size: luma R8 (P010:
    // R16) at full size, the interleaved chroma pair RG8 (RG16) at half;
    // UYVY's pairs RGBA8 at half the width, v210's groups two RGBA16 texels
    // each.
    for (int plane = 0; plane < planes; ++plane) {
      auto &staging = _impl->stagingTexture[plane];
      staging = device->newTexture();
      staging->setType(PhGpuTextureType::Texture2D);
      staging->setFormat(yuvPlaneGpuFormat(image.format(), plane));
      staging->setSize(
          phImagePlaneWidth(image.width(), image.format(), plane),
          phImagePlaneHeight(image.height(), image.format(), plane));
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

    // What the rest of the engine sees: an ordinary RGB texture.
    _impl->gpuTexture = device->newTexture();
    _impl->gpuTexture->setType(PhGpuTextureType::Texture2D);
    _impl->gpuTexture->setFormat(resolvedFormat);
    _impl->gpuTexture->setSize(image.width(), image.height());
    _impl->gpuTexture->setUsage(PhGpuTextureUsage::Sampler |
                                PhGpuTextureUsage::ColorTarget);
    _impl->gpuTexture->setMipLevels(1);
    if (!_impl->gpuTexture->create())
      return false;

    if (!currentSampler())
      return false;

    _impl->gpuWidth = image.width();
    _impl->gpuHeight = image.height();
    _impl->imageFormat = image.format();
  }

  auto cmdBuffer = device->acquireCommandBuffer();
  if (!cmdBuffer)
    return false;

  for (int plane = 0; plane < planes; ++plane)
    if (!_impl->stagingTexture[plane]->uploadFromImage(*cmdBuffer, image, true,
                                                       plane))
      return false;
  std::optional<PhLightCurveTexture> curved;
  if (const auto &curve = image.lightCurve()) {
    if (!_impl->prepareCurve(*device, *cmdBuffer, curve))
      return false;
    curved.emplace(*curve, *_impl->curveTexture, *_impl->curveSampler);
  }
  const PhLightCurveTexture *light = curved ? &*curved : nullptr;
  bool resolved = false;
  if (image.format() == PhPixelFormat::UYVY)
    resolved = PhYuvResolver::resolveUyvy(
        *cmdBuffer, *_impl->stagingTexture[0], *_impl->stagingSampler,
        image.yuvEncoding(), *_impl->gpuTexture, image.colorSpace(), light);
  else if (image.format() == PhPixelFormat::V210)
    resolved = PhYuvResolver::resolveV210(
        *cmdBuffer, *_impl->stagingTexture[0], *_impl->stagingSampler,
        image.yuvEncoding(), *_impl->gpuTexture, image.colorSpace(), light);
  else
    resolved = PhYuvResolver::resolve(
        *cmdBuffer, *_impl->stagingTexture[0], *_impl->stagingSampler,
        *_impl->stagingTexture[1], *_impl->chromaSampler, image.yuvEncoding(),
        *_impl->gpuTexture, image.colorSpace(), light);
  if (!resolved)
    return false;
  // Not waiting for idle, for the same reason as uploadDirect.
  cmdBuffer->submit(/*waitForIdle=*/false);

  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
  return true;
}

// A picture that is RGB already, but whose signal has a light curve: uploaded
// as it is, and turned into light in one pass.
bool PhTextureResource::uploadRgbResolved(const PhImage &image) {
  std::lock_guard lock(_impl->gpuMutex);

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  PhImage decompressed;
  const PhImage *pixels = &image;
  PhGpuTextureFormat format = gpuFormatFor(image.format());
  if (phIsBlockCompressed(image.format())) {
    // YCoCg blocks (Hap Q) on the CPU: they would take two passes, and nobody
    // is expected to keep a camera's log in them.
    if (deviceSamplesEveryPlane(*device, image.format()) &&
        !needsYCoCgResolve(image.format())) {
      format = blockGpuFormat(image.format());
    } else {
      if (!phDecompressBlockImage(image, decompressed))
        return false;
      pixels = &decompressed;
      format = gpuFormatFor(decompressed.format());
    }
  }
  if (format == PhGpuTextureFormat::Unknown)
    return false;

  auto &staging = _impl->stagingTexture[0];
  const bool needsCreate =
      !_impl->gpuReady || !_impl->gpuTexture || !staging ||
      !_impl->stagingSampler || _impl->gpuWidth != image.width() ||
      _impl->gpuHeight != image.height() ||
      _impl->imageFormat != image.format() || staging->format() != format ||
      _impl->gpuTexture->format() != PhGpuTextureFormat::RGBA16F;
  if (needsCreate) {
    const auto make = [&](std::unique_ptr<PhGpuTexture> &texture,
                          PhGpuTextureFormat of, PhGpuTextureUsage usage) {
      if (texture)
        texture->destroy();
      texture = device->newTexture();
      texture->setType(PhGpuTextureType::Texture2D);
      texture->setFormat(of);
      texture->setSize(image.width(), image.height());
      texture->setUsage(usage);
      texture->setMipLevels(1);
      return texture->create();
    };
    if (!make(staging, format, PhGpuTextureUsage::Sampler) ||
        !make(_impl->gpuTexture, PhGpuTextureFormat::RGBA16F,
              PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget))
      return false;
    if (_impl->stagingSampler)
      _impl->stagingSampler->destroy();
    _impl->stagingSampler = device->newSampler();
    _impl->stagingSampler->setMinFilter(PhGpuSamplerFilter::Nearest);
    _impl->stagingSampler->setMagFilter(PhGpuSamplerFilter::Nearest);
    if (!_impl->stagingSampler->create() || !currentSampler())
      return false;
    _impl->gpuWidth = image.width();
    _impl->gpuHeight = image.height();
    _impl->imageFormat = image.format();
  }

  auto cmdBuffer = device->acquireCommandBuffer();
  if (!cmdBuffer || !staging->uploadFromImage(*cmdBuffer, *pixels) ||
      !_impl->prepareCurve(*device, *cmdBuffer, image.lightCurve()) ||
      !PhYuvResolver::resolveRgb(
          *cmdBuffer, *staging, *_impl->stagingSampler, *_impl->gpuTexture,
          {*image.lightCurve(), *_impl->curveTexture, *_impl->curveSampler}))
    return false;
  // Not waiting for idle, for the same reason as uploadDirect.
  cmdBuffer->submit(/*waitForIdle=*/false);

  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
  return true;
}

PhGpuSampler *PhTextureResource::currentSampler() {
  const uint32_t key = static_cast<uint32_t>(_impl->minFilter) |
                       static_cast<uint32_t>(_impl->magFilter) << 1 |
                       static_cast<uint32_t>(_impl->wrapU) << 2 |
                       static_cast<uint32_t>(_impl->wrapV) << 4 |
                       static_cast<uint32_t>(_impl->anisotropic) << 6;
  if (auto it = _impl->samplers.find(key); it != _impl->samplers.end())
    return it->second.get();

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;

  auto sampler = gs->device()->newSampler();

  auto mapFilter = [](PhTextureFilter mode) {
    return mode == PhTextureFilter::Linear ? PhGpuSamplerFilter::Linear
                                           : PhGpuSamplerFilter::Nearest;
  };

  auto mapWrap = [](PhTextureWrap mode) {
    switch (mode) {
    case PhTextureWrap::ClampToEdge:
      return PhGpuSamplerAddressMode::ClampToEdge;
    case PhTextureWrap::MirroredRepeat:
      return PhGpuSamplerAddressMode::MirrorRepeat;
    case PhTextureWrap::Repeat:
    default:
      return PhGpuSamplerAddressMode::Repeat;
    }
  };

  sampler->setMinFilter(mapFilter(_impl->minFilter));
  sampler->setMagFilter(mapFilter(_impl->magFilter));
  sampler->setAddressModeU(mapWrap(_impl->wrapU));
  sampler->setAddressModeV(mapWrap(_impl->wrapV));
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setMaxAnisotropy(_impl->anisotropic ? 16.0f : 1.0f);
  if (!sampler->create())
    return nullptr;

  PhGpuSampler *created = sampler.get();
  _impl->samplers.emplace(key, std::move(sampler));
  return created;
}

bool PhTextureResource::createColorTarget(int width, int height,
                                          PhGpuTextureFormat format,
                                          uint32_t mipLevels) {
  if (width <= 0 || height <= 0)
    return false;

  std::lock_guard lock(_impl->gpuMutex);

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;

  auto *device = gs->device();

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
  _impl->gpuTexture->setMipLevels(std::max(mipLevels, 1u));

  if (!_impl->gpuTexture->create())
    return false;

  if (!currentSampler())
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

  if (!currentSampler())
    return false;

  _impl->gpuWidth = static_cast<int>(_impl->adoptedTexture->width());
  _impl->gpuHeight = static_cast<int>(_impl->adoptedTexture->height());
  _impl->imageFormat = PhImage::Format::Unknown;
  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
  return true;
}

PhGpuTexture *PhTextureResource::gpuTexture() const {
  if (!_impl->gpuReady)
    const_cast<PhTextureResource *>(this)->prepareGpuResources();
  return _impl->adoptedTexture ? _impl->adoptedTexture.get()
                               : _impl->gpuTexture.get();
}

PhGpuSampler *PhTextureResource::gpuSampler() const {
  if (!_impl->gpuReady)
    const_cast<PhTextureResource *>(this)->prepareGpuResources();
  std::lock_guard lock(_impl->gpuMutex);
  // Nothing to sample, so no sampler to hand out either.
  if (!_impl->gpuTexture && !_impl->adoptedTexture)
    return nullptr;
  return const_cast<PhTextureResource *>(this)->currentSampler();
}

bool PhTextureResource::isGpuReady() const { return _impl->gpuReady; }

namespace {

// The sampler settings are read under gpuMutex by whoever fetches the sampler,
// on the render thread, so they are written under it too.
template <typename T> bool assignLocked(std::mutex &mutex, T &field, T value) {
  std::lock_guard lock(mutex);
  if (field == value)
    return false;
  field = value;
  return true;
}

template <typename T> T readLocked(std::mutex &mutex, const T &field) {
  std::lock_guard lock(mutex);
  return field;
}

} // namespace

PhTextureFilter PhTextureResource::minFilter() const {
  return readLocked(_impl->gpuMutex, _impl->minFilter);
}

PhTextureFilter PhTextureResource::magFilter() const {
  return readLocked(_impl->gpuMutex, _impl->magFilter);
}

PhTextureWrap PhTextureResource::wrapU() const {
  return readLocked(_impl->gpuMutex, _impl->wrapU);
}

PhTextureWrap PhTextureResource::wrapV() const {
  return readLocked(_impl->gpuMutex, _impl->wrapV);
}

bool PhTextureResource::anisotropicFiltering() const {
  return readLocked(_impl->gpuMutex, _impl->anisotropic);
}

// A sampler setting only changes which sampler the next gpuSampler() hands
// out. The texture is left alone -- rebuilding it from here, on whatever thread
// the setter runs, would pull it out from under a renderer, and for a render
// target throw away what was drawn into it.
void PhTextureResource::setMinFilter(PhTextureFilter mode) {
  if (!assignLocked(_impl->gpuMutex, _impl->minFilter, mode))
    return;
  markDirty();
  notifyPropertyChanged("minFilter");
}

void PhTextureResource::setMagFilter(PhTextureFilter mode) {
  if (!assignLocked(_impl->gpuMutex, _impl->magFilter, mode))
    return;
  markDirty();
  notifyPropertyChanged("magFilter");
}

void PhTextureResource::setWrapU(PhTextureWrap mode) {
  if (!assignLocked(_impl->gpuMutex, _impl->wrapU, mode))
    return;
  markDirty();
  notifyPropertyChanged("wrapU");
}

void PhTextureResource::setWrapV(PhTextureWrap mode) {
  if (!assignLocked(_impl->gpuMutex, _impl->wrapV, mode))
    return;
  markDirty();
  notifyPropertyChanged("wrapV");
}

void PhTextureResource::setAnisotropicFiltering(bool enabled) {
  if (!assignLocked(_impl->gpuMutex, _impl->anisotropic, enabled))
    return;
  markDirty();
  notifyPropertyChanged("anisotropicFiltering");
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
  for (auto &[key, sampler] : _impl->samplers)
    sampler->destroy();
  _impl->samplers.clear();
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
  if (_impl->curveTexture) {
    _impl->curveTexture->destroy();
    _impl->curveTexture.reset();
  }
  if (_impl->curveSampler) {
    _impl->curveSampler->destroy();
    _impl->curveSampler.reset();
  }
  _impl->curve.reset();
  _impl->gpuReady = false;
  _impl->gpuWidth = 0;
  _impl->gpuHeight = 0;
  _impl->imageFormat = PhImage::Format::Unknown;
}

PH_REGISTRATION {
  PhType<PhTextureResource>("TextureResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::AssetKind, "texture")
      .typeMeta(PhMeta::AssetPreview, "texture")
      .typeMeta(PhMeta::AssetIcon, "photo")
      .typeMeta(PhMeta::AssetColor, "#ce9178")
      .base<PhResource>()
      .method("prepareGpuResources", &PhTextureResource::prepareGpuResources)
      .readOnlyProperty("isGpuReady", &PhTextureResource::isGpuReady)
      .meta(PhMeta::EditorVisible, false)
      .property("wrapU", &PhTextureResource::wrapU,
                &PhTextureResource::setWrapU)
      .meta(PhMeta::Description,
            "What is sampled past the left and right edges. Repeat tiles the "
            "picture, so linear filtering blends each edge with the opposite "
            "one; ClampToEdge keeps a single picture's edges clean.")
      .property("wrapV", &PhTextureResource::wrapV,
                &PhTextureResource::setWrapV)
      .meta(PhMeta::Description,
            "What is sampled past the top and bottom edges. Repeat tiles the "
            "picture, so linear filtering blends each edge with the opposite "
            "one; ClampToEdge keeps a single picture's edges clean.")
      .property("minFilter", &PhTextureResource::minFilter,
                &PhTextureResource::setMinFilter)
      .meta(PhMeta::Description,
            "How the picture is sampled when it is drawn smaller than it is.")
      .property("magFilter", &PhTextureResource::magFilter,
                &PhTextureResource::setMagFilter)
      .meta(PhMeta::Description,
            "How the picture is sampled when it is drawn larger than it is. "
            "Nearest keeps pixel art and test patterns sharp.")
      .property("anisotropicFiltering",
                &PhTextureResource::anisotropicFiltering,
                &PhTextureResource::setAnisotropicFiltering)
      .meta(PhMeta::Description,
            "Samples along the slant where the picture is seen at an angle -- "
            "a wall or a floor running away from the camera -- so it stays "
            "sharp one way without breaking up the other. Needs both filters "
            "Linear, and works best on a texture with mipmaps.");
}
