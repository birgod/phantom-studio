#include "codec/color/impl/PhCubeCodec.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhColorLut.hpp"

const std::vector<std::string> &PhCubeCodec::extensions() const {
  static const std::vector<std::string> kExtensions = {"cube"};
  return kExtensions;
}

bool PhCubeCodec::decode(const uint8_t *data, size_t size, std::string_view,
                         PhColorLut &out, std::string &error) const {
  return PhColorLut::parseCube(
      std::string_view(reinterpret_cast<const char *>(data), size), out,
      &error);
}

PH_REGISTRATION {
  PhType<PhCubeCodec>("CubeCodec")
      .module("Codec")
      .constructor<>()
      .base<PhColorLutCodecInterface>();
}