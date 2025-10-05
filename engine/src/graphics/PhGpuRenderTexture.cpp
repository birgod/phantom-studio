#include "PhGpuRenderTexture.hpp"
#include "PhReflection.hpp"
#include <bgfx/bgfx.h>

struct PhGpuRenderTexture::Impl {
  std::unique_ptr<PhGpuTexture2d> colorTexture;
  bgfx::TextureHandle colorHandle = BGFX_INVALID_HANDLE;
  bgfx::TextureHandle depthHandle = BGFX_INVALID_HANDLE;
  bgfx::FrameBufferHandle frameBuffer = BGFX_INVALID_HANDLE;
  int width = 0;
  int height = 0;
  PhGpuTexture::Format format = PhGpuTexture::Format::RGBA8;
  bool useDepth = true;
};

PhGpuRenderTexture::PhGpuRenderTexture(int width, int height,
                                       PhGpuTexture::Format format,
                                       bool useDepth)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  _impl->width = width;
  _impl->height = height;
  _impl->format = format;
  _impl->useDepth = useDepth;

  bgfx::TextureFormat::Enum bgfxFormat = bgfx::TextureFormat::RGBA8;
  switch (format) {
  case PhGpuTexture::Format::R8:
    bgfxFormat = bgfx::TextureFormat::R8;
    break;
  case PhGpuTexture::Format::RGB8:
    bgfxFormat = bgfx::TextureFormat::RGB8;
    break;
  case PhGpuTexture::Format::RGBA8:
    bgfxFormat = bgfx::TextureFormat::RGBA8;
    break;
  case PhGpuTexture::Format::R16F:
    bgfxFormat = bgfx::TextureFormat::R16F;
    break;
  case PhGpuTexture::Format::RGBA16F:
    bgfxFormat = bgfx::TextureFormat::RGBA16F;
    break;
  case PhGpuTexture::Format::R32F:
    bgfxFormat = bgfx::TextureFormat::R32F;
    break;
  case PhGpuTexture::Format::RGBA32F:
    bgfxFormat = bgfx::TextureFormat::RGBA32F;
    break;
  default:
    break;
  }

  uint64_t textureFlags =
      BGFX_TEXTURE_RT | BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT;
  _impl->colorHandle = bgfx::createTexture2D(
      static_cast<uint16_t>(width), static_cast<uint16_t>(height), false, 1,
      bgfxFormat, textureFlags, nullptr);

  if (useDepth) {
    _impl->depthHandle = bgfx::createTexture2D(
        static_cast<uint16_t>(width), static_cast<uint16_t>(height), false, 1,
        bgfx::TextureFormat::D24S8, BGFX_TEXTURE_RT, nullptr);

    bgfx::TextureHandle textures[2] = {_impl->colorHandle, _impl->depthHandle};
    _impl->frameBuffer = bgfx::createFrameBuffer(2, textures, false);
  } else {
    _impl->frameBuffer = bgfx::createFrameBuffer(1, &_impl->colorHandle, false);
  }

  _impl->colorTexture = std::make_unique<PhGpuTexture2d>();
}

PhGpuRenderTexture::~PhGpuRenderTexture() { destroy(); }

PhGpuRenderTexture::PhGpuRenderTexture(PhGpuRenderTexture &&) noexcept =
    default;
PhGpuRenderTexture &
PhGpuRenderTexture::operator=(PhGpuRenderTexture &&) noexcept = default;

void PhGpuRenderTexture::destroy() {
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

PhGpuTexture2d *PhGpuRenderTexture::getColorTexture() {
  return _impl->colorTexture.get();
}

const PhGpuTexture2d *PhGpuRenderTexture::getColorTexture() const {
  return _impl->colorTexture.get();
}

uint16_t PhGpuRenderTexture::getFrameBufferHandle() const {
  return _impl->frameBuffer.idx;
}

bool PhGpuRenderTexture::isValid() const {
  return bgfx::isValid(_impl->frameBuffer);
}

int PhGpuRenderTexture::width() const { return _impl->width; }
int PhGpuRenderTexture::height() const { return _impl->height; }
PhGpuTexture::Format PhGpuRenderTexture::format() const {
  return _impl->format;
}

PH_REGISTRATION {
  PhType<PhGpuRenderTexture>("PhGpuRenderTexture")
      .constructor<int, int>()
      .constructor<int, int, PhGpuTexture::Format>()
      .constructor<int, int, PhGpuTexture::Format, bool>()
      .base_class<PhObject>()
      .method("getColorTexture",
              static_cast<PhGpuTexture2d *(PhGpuRenderTexture::*)()>(
                  &PhGpuRenderTexture::getColorTexture))
      .readonly_property("frameBufferHandle",
                         &PhGpuRenderTexture::getFrameBufferHandle)
      .readonly_property("valid", &PhGpuRenderTexture::isValid)
      .readonly_property("width", &PhGpuRenderTexture::width)
      .readonly_property("height", &PhGpuRenderTexture::height)
      .readonly_property("format", &PhGpuRenderTexture::format)
      .method("destroy", &PhGpuRenderTexture::destroy);
}
