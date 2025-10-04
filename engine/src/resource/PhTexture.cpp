#include "PhTexture.hpp"
#include "PhReflection.hpp"
#include <bgfx/bgfx.h>

struct PhTexture::Impl {
  bgfx::TextureHandle handle = BGFX_INVALID_HANDLE;
  int width = 0;
  int height = 0;
  PhTexture::Format format = PhTexture::Format::Unknown;
  PhTexture::Filter minFilter = PhTexture::Filter::Linear;
  PhTexture::Filter magFilter = PhTexture::Filter::Linear;
  PhTexture::Wrap wrapU = PhTexture::Wrap::Repeat;
  PhTexture::Wrap wrapV = PhTexture::Wrap::Repeat;
};

PhTexture::PhTexture() : PhResource(), _impl(std::make_unique<Impl>()) {}

PhTexture::~PhTexture() { stop(); }

PhTexture::PhTexture(PhTexture &&) noexcept = default;
PhTexture &PhTexture::operator=(PhTexture &&) noexcept = default;

void PhTexture::start() {
  PhResource::start();
  if (!isValid()) {
    uploadToGPU();
  }
}

void PhTexture::stop() {
  if (bgfx::isValid(_impl->handle)) {
    bgfx::destroy(_impl->handle);
    _impl->handle = BGFX_INVALID_HANDLE;
  }
  PhResource::stop();
}

int PhTexture::width() const { return _impl->width; }

int PhTexture::height() const { return _impl->height; }

PhTexture::Format PhTexture::format() const { return _impl->format; }

void PhTexture::setFilterMode(Filter min, Filter mag) {
  _impl->minFilter = min;
  _impl->magFilter = mag;

  if (bgfx::isValid(_impl->handle)) {
    uint32_t flags = BGFX_SAMPLER_NONE;

    // Min filter
    switch (min) {
    case Filter::Nearest:
      flags |= BGFX_SAMPLER_MIN_POINT;
      break;
    case Filter::Linear:
      flags |= BGFX_SAMPLER_MIN_ANISOTROPIC;
      break;
    case Filter::Trilinear:
      flags |= BGFX_SAMPLER_MIN_ANISOTROPIC;
      break;
    }

    // Mag filter
    switch (mag) {
    case Filter::Nearest:
      flags |= BGFX_SAMPLER_MAG_POINT;
      break;
    case Filter::Linear:
      flags |= BGFX_SAMPLER_MAG_ANISOTROPIC;
      break;
    case Filter::Trilinear:
      flags |= BGFX_SAMPLER_MAG_ANISOTROPIC;
      break;
    }

    bgfx::setTexture(0, BGFX_INVALID_HANDLE, _impl->handle, flags);
  }
}

PhTexture::Filter PhTexture::getMinFilter() const { return _impl->minFilter; }

PhTexture::Filter PhTexture::getMagFilter() const { return _impl->magFilter; }

void PhTexture::setWrapMode(Wrap u, Wrap v) {
  _impl->wrapU = u;
  _impl->wrapV = v;

  if (bgfx::isValid(_impl->handle)) {
    uint32_t flags = BGFX_SAMPLER_NONE;

    // Wrap U
    switch (u) {
    case Wrap::Repeat:
      break;
    case Wrap::Clamp:
      flags |= BGFX_SAMPLER_U_CLAMP;
      break;
    case Wrap::Mirror:
      flags |= BGFX_SAMPLER_U_MIRROR;
      break;
    }

    // Wrap V
    switch (v) {
    case Wrap::Repeat:
      break;
    case Wrap::Clamp:
      flags |= BGFX_SAMPLER_V_CLAMP;
      break;
    case Wrap::Mirror:
      flags |= BGFX_SAMPLER_V_MIRROR;
      break;
    }

    bgfx::setTexture(0, BGFX_INVALID_HANDLE, _impl->handle, flags);
  }
}

PhTexture::Wrap PhTexture::getWrapU() const { return _impl->wrapU; }

PhTexture::Wrap PhTexture::getWrapV() const { return _impl->wrapV; }

uint16_t PhTexture::getNativeHandle() const { return _impl->handle.idx; }

bool PhTexture::isValid() const { return bgfx::isValid(_impl->handle); }

void PhTexture::uploadToGPU() {
  // Base implementation does nothing
  // Derived classes should override this
}

void PhTexture::setTextureData(int width, int height, Format format,
                               const void *data, size_t size) {
  _impl->width = width;
  _impl->height = height;
  _impl->format = format;

  // Destroy old texture if exists
  if (bgfx::isValid(_impl->handle)) {
    bgfx::destroy(_impl->handle);
    _impl->handle = BGFX_INVALID_HANDLE;
  }

  // Map format to bgfx format
  bgfx::TextureFormat::Enum bgfxFormat = bgfx::TextureFormat::RGBA8;
  switch (format) {
  case Format::R8:
    bgfxFormat = bgfx::TextureFormat::R8;
    break;
  case Format::RGB8:
    bgfxFormat = bgfx::TextureFormat::RGB8;
    break;
  case Format::RGBA8:
    bgfxFormat = bgfx::TextureFormat::RGBA8;
    break;
  case Format::R16F:
    bgfxFormat = bgfx::TextureFormat::R16F;
    break;
  case Format::RGBA16F:
    bgfxFormat = bgfx::TextureFormat::RGBA16F;
    break;
  case Format::R32F:
    bgfxFormat = bgfx::TextureFormat::R32F;
    break;
  case Format::RGBA32F:
    bgfxFormat = bgfx::TextureFormat::RGBA32F;
    break;
  default:
    return;
  }

  // Create texture
  if (data && size > 0) {
    const bgfx::Memory *mem = bgfx::copy(data, static_cast<uint32_t>(size));
    _impl->handle = bgfx::createTexture2D(
        static_cast<uint16_t>(width), static_cast<uint16_t>(height), false, 1,
        bgfxFormat, BGFX_TEXTURE_NONE, mem);
  } else {
    _impl->handle = bgfx::createTexture2D(
        static_cast<uint16_t>(width), static_cast<uint16_t>(height), false, 1,
        bgfxFormat, BGFX_TEXTURE_NONE, nullptr);
  }

  setSize(size);
  markDirty();
}

// Registration
PH_REGISTRATION {
  PhType<PhTexture>("PhTexture")
      .constructor<>()
      .base_class<PhResource>()
      .begin_enum<PhTexture::Filter>("Filter")
      .value("Nearest", PhTexture::Filter::Nearest)
      .value("Linear", PhTexture::Filter::Linear)
      .value("Trilinear", PhTexture::Filter::Trilinear)
      .end_enum()
      .begin_enum<PhTexture::Wrap>("Wrap")
      .value("Repeat", PhTexture::Wrap::Repeat)
      .value("Clamp", PhTexture::Wrap::Clamp)
      .value("Mirror", PhTexture::Wrap::Mirror)
      .end_enum()
      .begin_enum<PhTexture::Format>("Format")
      .value("Unknown", PhTexture::Format::Unknown)
      .value("R8", PhTexture::Format::R8)
      .value("RGB8", PhTexture::Format::RGB8)
      .value("RGBA8", PhTexture::Format::RGBA8)
      .value("R16F", PhTexture::Format::R16F)
      .value("RGBA16F", PhTexture::Format::RGBA16F)
      .value("R32F", PhTexture::Format::R32F)
      .value("RGBA32F", PhTexture::Format::RGBA32F)
      .end_enum()
      .readonly_property("width", &PhTexture::width)
      .readonly_property("height", &PhTexture::height)
      .readonly_property("format", &PhTexture::format)
      .readonly_property("minFilter", &PhTexture::getMinFilter)
      .readonly_property("magFilter", &PhTexture::getMagFilter)
      .readonly_property("wrapU", &PhTexture::getWrapU)
      .readonly_property("wrapV", &PhTexture::getWrapV)
      .readonly_property("nativeHandle", &PhTexture::getNativeHandle)
      .readonly_property("valid", &PhTexture::isValid)
      .method("setFilterMode", &PhTexture::setFilterMode)
      .method("setWrapMode", &PhTexture::setWrapMode)
      .method("start", &PhTexture::start)
      .method("stop", &PhTexture::stop);
}
