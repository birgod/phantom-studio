#include "PhTexture.hpp"
#include "PhReflection.hpp"
#include <bgfx/bgfx.h>

uint32_t PhTexture::buildSamplerFlags(Filter min, Filter mag, Wrap u, Wrap v) {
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

  // Wrap U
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

  // Wrap V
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

// Registration
PH_REGISTRATION {
  PhType<PhTexture>("PhTexture")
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
      .end_enum();
}
