#include "PhMaskMaterial2d.hpp"
#include <cstring>

namespace {
struct MaskFragUniform {
  float tint[4];
};
} // namespace

PhByteArray PhMaskMaterial2d::fragmentUniform(float opacity,
                                              bool /*hasTexture*/) const {
  MaskFragUniform frag{};
  frag.tint[0] = fillColor.r;
  frag.tint[1] = fillColor.g;
  frag.tint[2] = fillColor.b;
  frag.tint[3] = fillColor.a * opacity;
  return PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag));
}
