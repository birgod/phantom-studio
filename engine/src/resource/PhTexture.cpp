#include "PhTexture.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuTexture.hpp"
#include "PhGraphicsServer.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include <iostream>
#include <mutex>

struct PhTexture::Impl {
  std::shared_ptr<PhImage> image;
  std::unique_ptr<PhGpuTexture> gpuTexture;
  std::unique_ptr<PhGpuSampler> gpuSampler;
  bool gpuReady = false;

  mutable std::mutex gpuMutex;

  // Sampler settings
  PhTexture::FilterMode minFilter = PhTexture::FilterMode::Linear;
  PhTexture::FilterMode magFilter = PhTexture::FilterMode::Linear;
  PhTexture::WrapMode wrapU = PhTexture::WrapMode::Repeat;
  PhTexture::WrapMode wrapV = PhTexture::WrapMode::Repeat;
  PhTexture::WrapMode wrapW = PhTexture::WrapMode::Repeat;
};

PhTexture::PhTexture() : _impl(std::make_unique<Impl>()) {}

PhTexture::~PhTexture() {
  if (_impl->gpuTexture) {
    _impl->gpuTexture->destroy();
  }
  if (_impl->gpuSampler) {
    _impl->gpuSampler->destroy();
  }
}

void PhTexture::setImage(std::shared_ptr<PhImage> image) {
  _impl->image = image;
  _impl->gpuReady = false;
  markDirty();
}

std::shared_ptr<PhImage> PhTexture::getImage() const { return _impl->image; }

void PhTexture::prepareGpuResources() {
  std::lock_guard lock(_impl->gpuMutex);
  if (!_impl->image || _impl->gpuReady) {
    return;
  }

  auto *engine = &PhEngine::getInstance();
  auto *gs = engine->getServer<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) {
    std::cerr << "Error: Graphics server not available" << std::endl;
    return;
  }

  auto *device = gs->getDevice();

  // Create GPU texture
  _impl->gpuTexture = device->newTexture();
  _impl->gpuTexture->setType(PhGpuTextureType::Texture2D);

  // Map PhImage format to GPU texture format
  PhGpuTextureFormat texFormat = PhGpuTextureFormat::RGBA8;
  switch (_impl->image->format()) {
  case PhImage::Format::R8:
    texFormat = PhGpuTextureFormat::R8;
    break;
  case PhImage::Format::RGB8:
    texFormat = PhGpuTextureFormat::RGBA8; // RGB8 not supported, use RGBA8
    break;
  case PhImage::Format::RGBA8:
    texFormat = PhGpuTextureFormat::RGBA8;
    break;
  default:
    std::cerr << "Error: Unsupported image format" << std::endl;
    return;
  }

  _impl->gpuTexture->setFormat(texFormat);
  _impl->gpuTexture->setSize(_impl->image->width(), _impl->image->height());
  _impl->gpuTexture->setUsage(PhGpuTextureUsage::Sampler);
  _impl->gpuTexture->setMipLevels(1);

  if (!_impl->gpuTexture->create()) {
    std::cerr << "Error: Failed to create GPU texture" << std::endl;
    return;
  }

  // Upload texture data
  auto cmdBuffer = device->acquireCommandBuffer();
  if (cmdBuffer) {
    _impl->gpuTexture->uploadFromImage(*cmdBuffer, *_impl->image);
    cmdBuffer->submit();
  } else {
    std::cerr << "Error: Failed to acquire command buffer" << std::endl;
    return;
  }

  // Create sampler
  _impl->gpuSampler = device->newSampler();

  // Map filter modes
  auto mapFilter = [](FilterMode mode) {
    return mode == FilterMode::Linear ? PhGpuSamplerFilter::Linear
                                      : PhGpuSamplerFilter::Nearest;
  };

  // Map wrap modes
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

  if (!_impl->gpuSampler->create()) {
    std::cerr << "Error: Failed to create GPU sampler" << std::endl;
    return;
  }

  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();

  std::cout << "PhTexture: GPU resources prepared (" << _impl->image->width()
            << "x" << _impl->image->height() << ")" << std::endl;
}

PhGpuTexture *PhTexture::getGpuTexture() const {
  if (!_impl->gpuReady && _impl->image)
    const_cast<PhTexture *>(this)->prepareGpuResources();
  return _impl->gpuTexture.get();
}

PhGpuSampler *PhTexture::getGpuSampler() const {
  if (!_impl->gpuReady && _impl->image)
    const_cast<PhTexture *>(this)->prepareGpuResources();
  return _impl->gpuSampler.get();
}

bool PhTexture::isGpuReady() const { return _impl->gpuReady; }

void PhTexture::setMinFilter(FilterMode mode) {
  _impl->minFilter = mode;
  _impl->gpuReady = false;
  markDirty();
}

void PhTexture::setMagFilter(FilterMode mode) {
  _impl->magFilter = mode;
  _impl->gpuReady = false;
  markDirty();
}

void PhTexture::setWrapU(WrapMode mode) {
  _impl->wrapU = mode;
  _impl->gpuReady = false;
  markDirty();
}

void PhTexture::setWrapV(WrapMode mode) {
  _impl->wrapV = mode;
  _impl->gpuReady = false;
  markDirty();
}

void PhTexture::setWrapW(WrapMode mode) {
  _impl->wrapW = mode;
  _impl->gpuReady = false;
  markDirty();
}

void PhTexture::enabled() {
  // Called when resource is enabled
  if (isDirty() && _impl->image) {
    prepareGpuResources();
  }
}

void PhTexture::disabled() {
  // Called when resource is disabled
  // GPU resources are kept alive, just mark for potential cleanup
}

PH_REGISTRATION {
  PhType<PhTexture>("PhTexture")
      .constructor<>()
      .base_class<PhResource>()
      .method("setImage", &PhTexture::setImage)
      .method("getImage", &PhTexture::getImage)
      .method("prepareGpuResources", &PhTexture::prepareGpuResources)
      .readonly_property("isGpuReady", &PhTexture::isGpuReady);
}
