#include "PhRenderTexture.hpp"
#include "PhReflection.hpp"
#include <bgfx/bgfx.h>

struct PhRenderTexture::Impl {
  std::unique_ptr<PhTexture2d> colorTexture;
  bgfx::TextureHandle colorHandle = BGFX_INVALID_HANDLE;
  bgfx::TextureHandle depthHandle = BGFX_INVALID_HANDLE;
  bgfx::FrameBufferHandle frameBuffer = BGFX_INVALID_HANDLE;
  int width = 0;
  int height = 0;
  PhTexture::Format format = PhTexture::Format::RGBA8;
  bool useDepth = true;
};

PhRenderTexture::PhRenderTexture(int width, int height,
                                 PhTexture::Format format, bool useDepth)
    : PhResource(), _impl(std::make_unique<Impl>()) {
  _impl->width = width;
  _impl->height = height;
  _impl->format = format;
  _impl->useDepth = useDepth;

  // Convert format to bgfx format
  bgfx::TextureFormat::Enum bgfxFormat = bgfx::TextureFormat::RGBA8;
  switch (format) {
  case PhTexture::Format::R8:
    bgfxFormat = bgfx::TextureFormat::R8;
    break;
  case PhTexture::Format::RGB8:
    bgfxFormat = bgfx::TextureFormat::RGB8;
    break;
  case PhTexture::Format::RGBA8:
    bgfxFormat = bgfx::TextureFormat::RGBA8;
    break;
  case PhTexture::Format::R16F:
    bgfxFormat = bgfx::TextureFormat::R16F;
    break;
  case PhTexture::Format::RGBA16F:
    bgfxFormat = bgfx::TextureFormat::RGBA16F;
    break;
  case PhTexture::Format::R32F:
    bgfxFormat = bgfx::TextureFormat::R32F;
    break;
  case PhTexture::Format::RGBA32F:
    bgfxFormat = bgfx::TextureFormat::RGBA32F;
    break;
  default:
    break;
  }

  // Create render target color texture
  uint64_t textureFlags =
      BGFX_TEXTURE_RT | BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT;
  _impl->colorHandle = bgfx::createTexture2D(
      static_cast<uint16_t>(width), static_cast<uint16_t>(height), false, 1,
      bgfxFormat, textureFlags, nullptr);

  // Create framebuffer
  if (useDepth) {
    _impl->depthHandle = bgfx::createTexture2D(
        static_cast<uint16_t>(width), static_cast<uint16_t>(height), false, 1,
        bgfx::TextureFormat::D24S8, BGFX_TEXTURE_RT, nullptr);

    bgfx::TextureHandle textures[2] = {_impl->colorHandle, _impl->depthHandle};
    _impl->frameBuffer = bgfx::createFrameBuffer(2, textures, false);
  } else {
    _impl->frameBuffer = bgfx::createFrameBuffer(1, &_impl->colorHandle, false);
  }

  // Create PhTexture2d wrapper for color texture
  _impl->colorTexture = std::make_unique<PhTexture2d>();

  // Calculate resource size
  int channels = 0;
  switch (format) {
  case PhTexture::Format::R8:
    channels = 1;
    break;
  case PhTexture::Format::RGB8:
    channels = 3;
    break;
  case PhTexture::Format::RGBA8:
    channels = 4;
    break;
  case PhTexture::Format::R16F:
    channels = 2;
    break;
  case PhTexture::Format::RGBA16F:
    channels = 8;
    break;
  case PhTexture::Format::R32F:
    channels = 4;
    break;
  case PhTexture::Format::RGBA32F:
    channels = 16;
    break;
  default:
    break;
  }
  size_t colorSize = width * height * channels;
  size_t depthSize = useDepth ? width * height * 4 : 0;
  setSize(colorSize + depthSize);
}

PhRenderTexture::~PhRenderTexture() {
  if (bgfx::isValid(_impl->frameBuffer)) {
    bgfx::destroy(_impl->frameBuffer);
    _impl->frameBuffer = BGFX_INVALID_HANDLE;
  }

  if (bgfx::isValid(_impl->colorHandle)) {
    bgfx::destroy(_impl->colorHandle);
    _impl->colorHandle = BGFX_INVALID_HANDLE;
  }

  if (bgfx::isValid(_impl->depthHandle)) {
    bgfx::destroy(_impl->depthHandle);
    _impl->depthHandle = BGFX_INVALID_HANDLE;
  }
}

PhRenderTexture::PhRenderTexture(PhRenderTexture &&) noexcept = default;
PhRenderTexture &
PhRenderTexture::operator=(PhRenderTexture &&) noexcept = default;

PhTexture2d *PhRenderTexture::getColorTexture() {
  return _impl->colorTexture.get();
}

const PhTexture2d *PhRenderTexture::getColorTexture() const {
  return _impl->colorTexture.get();
}

uint16_t PhRenderTexture::getFrameBufferHandle() const {
  return _impl->frameBuffer.idx;
}

bool PhRenderTexture::isValid() const {
  return bgfx::isValid(_impl->frameBuffer);
}

int PhRenderTexture::width() const { return _impl->width; }

int PhRenderTexture::height() const { return _impl->height; }

PhTexture::Format PhRenderTexture::format() const { return _impl->format; }

// Registration
PH_REGISTRATION {
  PhType<PhRenderTexture>("PhRenderTexture")
      .constructor<int, int>()
      .constructor<int, int, PhTexture::Format>()
      .constructor<int, int, PhTexture::Format, bool>()
      .base_class<PhResource>()
      .readonly_property("colorTexture", &PhRenderTexture::getColorTexture)
      .readonly_property("frameBufferHandle",
                         &PhRenderTexture::getFrameBufferHandle)
      .readonly_property("valid", &PhRenderTexture::isValid)
      .readonly_property("width", &PhRenderTexture::width)
      .readonly_property("height", &PhRenderTexture::height)
      .readonly_property("format", &PhRenderTexture::format);
}
