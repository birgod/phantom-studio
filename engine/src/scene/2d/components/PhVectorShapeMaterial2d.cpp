#include "PhVectorShapeMaterial2d.hpp"
#include <cstring>

namespace {
struct MaskFragUniform {
  float tint[4];
  float params[4]; // params[0]: fade gamma
};
static_assert(sizeof(MaskFragUniform) == 32);
} // namespace

PhByteArray
PhVectorShapeMaterial2d::fragmentUniform(float opacity, bool /*hasTexture*/,
                                         const PhColor &tint) const {
  MaskFragUniform frag{};
  frag.tint[0] = fillColor.r * tint.r;
  frag.tint[1] = fillColor.g * tint.g;
  frag.tint[2] = fillColor.b * tint.b;
  frag.tint[3] = fillColor.a * tint.a * opacity;
  frag.params[0] = fadeGamma;
  return PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag));
}
