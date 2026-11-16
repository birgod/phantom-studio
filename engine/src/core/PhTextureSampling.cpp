#include "core/PhTextureSampling.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhEnum<PhTextureFilter>("TextureFilter")
      .module("Core")
      .value("Nearest", PhTextureFilter::Nearest)
      .value("Linear", PhTextureFilter::Linear);

  PhEnum<PhTextureWrap>("TextureWrap")
      .module("Core")
      .value("Repeat", PhTextureWrap::Repeat)
      .value("ClampToEdge", PhTextureWrap::ClampToEdge)
      .value("MirroredRepeat", PhTextureWrap::MirroredRepeat);
}
