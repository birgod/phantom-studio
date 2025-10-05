#include "PhGpuTexture.hpp"
#include "PhReflection.hpp"
#include <bgfx/bgfx.h>

uint32_t PhGpuTexture::buildSamplerFlags(Filter min, Filter mag, Wrap u,
                                         Wrap v) {
  uint32_t flags = BGFX_SAMPLER_NONE;

  switch (min) {
  case Filter::Nearest:
    flags |= BGFX_SAMPLER_MIN_POINT;
    break;
  case Filter::Linear:
  case Filter::Trilinear:
    flags |= BGFX_SAMPLER_MIN_ANISOTROPIC;
    break;
  }

  switch (mag) {
  case Filter::Nearest:
    flags |= BGFX_SAMPLER_MAG_POINT;
    break;
  case Filter::Linear:
  case Filter::Trilinear:
    flags |= BGFX_SAMPLER_MAG_ANISOTROPIC;
    break;
  }

  switch (u) {
  case Wrap::Clamp:
    flags |= BGFX_SAMPLER_U_CLAMP;
    break;
  case Wrap::Mirror:
    flags |= BGFX_SAMPLER_U_MIRROR;
    break;
  default:
    break;
  }

  switch (v) {
  case Wrap::Clamp:
    flags |= BGFX_SAMPLER_V_CLAMP;
    break;
  case Wrap::Mirror:
    flags |= BGFX_SAMPLER_V_MIRROR;
    break;
  default:
    break;
  }

  return flags;
}

PH_REGISTRATION {
  PhType<PhGpuTexture>("PhGpuTexture")
      .base_class<PhObject>()
      .begin_enum<PhGpuTexture::Filter>("Filter")
      .value("Nearest", PhGpuTexture::Filter::Nearest)
      .value("Linear", PhGpuTexture::Filter::Linear)
      .value("Trilinear", PhGpuTexture::Filter::Trilinear)
      .end_enum()
      .begin_enum<PhGpuTexture::Wrap>("Wrap")
      .value("Repeat", PhGpuTexture::Wrap::Repeat)
      .value("Clamp", PhGpuTexture::Wrap::Clamp)
      .value("Mirror", PhGpuTexture::Wrap::Mirror)
      .end_enum()
      .begin_enum<PhGpuTexture::Format>("Format")
      .value("Unknown", PhGpuTexture::Format::Unknown)
      .value("R8", PhGpuTexture::Format::R8)
      .value("RGB8", PhGpuTexture::Format::RGB8)
      .value("RGBA8", PhGpuTexture::Format::RGBA8)
      .value("R16F", PhGpuTexture::Format::R16F)
      .value("RGBA16F", PhGpuTexture::Format::RGBA16F)
      .value("R32F", PhGpuTexture::Format::R32F)
      .value("RGBA32F", PhGpuTexture::Format::RGBA32F)
      .end_enum();
}
