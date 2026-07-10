#include "PhVectorShapeMaterial2d.hpp"
#include <cstring>

namespace {
struct MaskFragUniform {
  float tint[4];
};
} // namespace

PhByteArray PhVectorShapeMaterial2d::fragmentUniform(float opacity, bool /*hasTexture*/,
                                              const PhColor &tint) const {
  MaskFragUniform frag{};
  frag.tint[0] = fillColor.r * tint.r;
  frag.tint[1] = fillColor.g * tint.g;
  frag.tint[2] = fillColor.b * tint.b;
  frag.tint[3] = fillColor.a * tint.a * opacity;
  return PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag));
}
